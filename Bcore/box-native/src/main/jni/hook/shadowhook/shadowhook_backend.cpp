#include "shadowhook_backend.h"

#include <dlfcn.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <mutex>

#include <shadowhook.h>

#include "log.h"

namespace box::hook {
namespace {

std::once_flag g_init_once;
std::atomic<bool> g_ready{false};

// ShadowHook 初始化用的探测库。sh_linker_init() 的最后一步是
//   dlopen("libshadowhook_nothing.so", RTLD_NOW)
// 它靠这次加载让 linker 走一遍 soinfo 布局扫描（load_bias / name / phdr / phnum /
// constructors_called 的偏移全靠扫描确定）。拿不到这个库就整条初始化失败，
// init-errno = 12（SHADOWHOOK_ERRNO_INIT_LINKER），后续 hook_sym_* 全部不可用。
constexpr char kProbeLibraryName[] = "libshadowhook_nothing.so";

// 按“先按名、再按本库所在目录”的顺序把探测库预加载进来，让 ShadowHook 自己那次
// 按名 dlopen 必定命中（bionic 按名查找会先在已加载库的 soname 里匹配，不再走路径
// 搜索）。为什么需要这一步：
//   * 宿主进程有 nativeLibraryDir 在搜索路径里，按名能直接找到；
//   * 访客进程是 LD_PRELOAD 进 <私有目录>/files/.shim/libvmpreload.so 的，搜索路径
//     只剩 LD_LIBRARY_PATH + 系统目录。shim 解包清单里虽然也列了它（见
//     config/framework_config 的 shim 表，宿主下发），但只要有一份进程里目录不同（例如库从
//     APK 内路径 "base.apk!/lib/arm64-v8a/" 加载），按名查找就会落空。
// 加载成功的句柄故意不 dlclose：它要一直活到进程结束。
bool preload_probe_library() {
    // 搜索路径里就有（或已经加载过）：什么都不用做。
    if (dlopen(kProbeLibraryName, RTLD_NOW) != nullptr) {
        return true;
    }

    // 退化成按本库所在目录拼绝对路径。dli_fname 可能是真实路径，也可能是
    // ".../base.apk!/lib/arm64-v8a/libvmpreload.so" 这种 APK 内路径，两种都能直接
    // 交给 dlopen。
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&preload_probe_library), &info) == 0 ||
        info.dli_fname == nullptr) {
        return false;
    }
    const char *slash = strrchr(info.dli_fname, '/');
    if (slash == nullptr) {
        return false;
    }
    const size_t directory_length = static_cast<size_t>(slash - info.dli_fname);
    if (directory_length + 1 + sizeof(kProbeLibraryName) > PATH_MAX) {
        return false;
    }

    char path[PATH_MAX];
    memcpy(path, info.dli_fname, directory_length);
    path[directory_length] = '/';
    memcpy(path + directory_length + 1, kProbeLibraryName, sizeof(kProbeLibraryName));
    return dlopen(path, RTLD_NOW) != nullptr;
}

// 把 ShadowHook 错误码翻成日志。只对「失败后怎么处理」有区别的几类单独说明，其余打
// errmsg。
void log_hook_failure(const char *symbol, int error_number) {
    const char *message = shadowhook_to_errmsg(error_number);
    switch (error_number) {
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_EXIT:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_ENTER:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_REWRITE:
            // 该 ELF 的 island 内存池已耗尽（4KB 页约 256 个 hook 点，16KB 页约
            // 1024 个）。库的容量上限，非配置错误：调用方应降级到 PLT 腿或放弃。
            break;
        case SHADOWHOOK_ERRNO_HOOK_DUP:
        case SHADOWHOOK_ERRNO_DUP:
            // 同一地址 + 同一替换实现已装过（multi 模式返回 DUP），视为已生效。
            break;
        case SHADOWHOOK_ERRNO_MODE_CONFLICT:
            // 该地址已有别的框架用 unique 模式下了 hook，多模式不能共存。强行安装会把
            // 别人的代理从链上摘掉，只能放弃。
            break;
        default:
            LOGE("hook inline: %s failed: %d - %s", symbol, error_number, message);
            break;
    }
}

}  // namespace

bool shadowhook_prepare() noexcept {
    std::call_once(g_init_once, [] {
        // 先保证 sh_linker_init() 要 dlopen 的探测库能被按名找到：找不到时整条初始化
        // 以 errno 12（INIT_LINKER）失败，PLT 腿会跟着一起废掉（ByteHook 的 dl-init
        // 监视也建在 sh_linker_init 之上）。见 preload_probe_library() 的注释。
        // 这里不做“失败就返回”：预加载只是提高成功率，真正的判定权在 shadowhook_init。
        const bool probe_ready = preload_probe_library();

        // 初始化期间临时打开 ShadowHook 自己的日志（INFO / ERROR）。它的诊断
        // （linker: check soinfo_offset_scan_ok FAILED / dlopen nothing.so FAILED /
        // 符号解析失败…）全部走 SH_LOG_INFO / SH_LOG_ERROR，而这两组宏由 sh_log_priority
        // 门控 —— 默认（release 构建）是 SILENT，init 失败在 logcat 里就只剩
        // “init-errno: 12” 这一行，无法定位。init 是进程级一次性动作，结束后立刻恢复
        // 原优先级，代价只是启动时多十几行日志。
        // 注意 debuggable 是 shadowhook_init 的参数，必须在调用时传进去：init 内部会
        // 用这个值覆盖全局优先级，事先调 set_debuggable 会被它冲掉。
        const bool previous_debuggable = shadowhook_get_debuggable();

        // 默认模式选 MULTI：SHARED 要求替换函数用 SHADOWHOOK_POP_STACK() 等宏清理帧栈，
        // 本项目不调用；MULTI 不需要清理，且能与其它框架的 shared/multi 代理共存。默认
        // 模式只影响不带 flags 的 API，我们每次安装都显式带 SHADOWHOOK_HOOK_WITH_MULTI_MODE。
        // 重复 init 安全：只认第一次（第二次传的 debuggable 会被忽略，也不会再打日志）。
        const int status = shadowhook_init(SHADOWHOOK_MODE_MULTI, true);
        shadowhook_set_debuggable(previous_debuggable);

        if (status != 0) {
            // ShadowHook 2.0.1 头文件声明了 shadowhook_get_init_errno()，但 AAR 里的
            // libshadowhook.so 没导出它（只有 shadowhook_get_errno）；初始化错误已由
            // init 写进 errno，这里读到的就是 init-errno。
            const int error_number = shadowhook_get_errno();
            LOGE("hook backend: shadowhook_init failed: %d - %s", error_number,
                 shadowhook_to_errmsg(error_number));

            // 按 errno 给出可执行的下一步。这条日志必须写清楚，因为失败会让整条 PLT
            // 腿（ByteHook 1.1.x 的 dl-init 监视建立在 shadowhook 的 linker 模块上）
            // 一起失效，现象是“所有普通符号静默退回 Dobby inline”。
            switch (error_number) {
                case SHADOWHOOK_ERRNO_INIT_LINKER:
                    // 12：sh_linker_init() 失败，只有三种成因（都已实证）：
                    //   a. dlopen(<探测库>) 拿不到 —— 该库没被打进 APK / 没被解包到
                    //      shim 目录 / 不在 linker 搜索路径里；
                    //   b. 系统 linker 不是 AArch64（Houdini、32 位兼容层），
                    //      sh_linker_check_arch() 直接拒绝；
                    //   c. linker 的 soinfo 布局扫描失败（新 Android 版本改了
                    //      call_constructors 相关字段时会出现，需升级 ShadowHook）。
                    if (probe_ready) {
                        LOGE("hook backend: %s is loadable, so sh_linker_init() failed "
                             "inside shadowhook (linker arch mismatch or soinfo layout "
                             "scan). PLT hook disabled; falling back to inline",
                             kProbeLibraryName);
                    } else {
                        LOGE("hook backend: %s is NOT loadable in this process; add it to "
                             "the shim/extraction lists and the APK jniLibs. PLT hook "
                             "disabled; falling back to inline",
                             kProbeLibraryName);
                    }
                    break;
                case SHADOWHOOK_ERRNO_INIT_SAFE:
                    LOGE("hook backend: shadowhook's safe module failed (libc symbol "
                         "lookup); PLT hook disabled");
                    break;
                case SHADOWHOOK_ERRNO_DISABLED:
                    LOGE("hook backend: shadowhook was disabled before init; PLT hook "
                         "disabled");
                    break;
                default:
                    break;
            }
            return;
        }

        g_ready.store(true, std::memory_order_release);
    });
    return g_ready.load(std::memory_order_acquire);
}

bool shadowhook_ready() noexcept {
    return g_ready.load(std::memory_order_acquire);
}

InlineOutcome shadowhook_install(const HookInstall &request) noexcept {
    if (request.target == nullptr) {
        LOGE("hook inline: %s: symbol not found", request.symbol);
        return InlineOutcome::kFailed;
    }
    if (request.replacement == nullptr) {
        LOGE("hook inline: %s: null replacement", request.symbol);
        return InlineOutcome::kFailed;
    }
    if (!shadowhook_prepare()) {
        return InlineOutcome::kFailed;
    }

    // 直接用 dlsym 的地址，不走 shadowhook_hook_sym_name()：后者要重新 dlopen/dlsym，
    // 且按名字查在访客 linker namespace 下不一定成立；按地址安装不受影响。orig_addr
    // 在 multi 模式下是必需参数（维护代理链）。HookSlot 只认第一次发布，故转发到的是
    // 「安装时」的下一层，语义与 Dobby 腿一致。
    void *original = nullptr;
    void *stub = shadowhook_hook_func_addr_2(
        request.target, reinterpret_cast<void *>(request.replacement), &original,
        SHADOWHOOK_HOOK_WITH_MULTI_MODE);
    if (stub == nullptr) {
        const int error_number = shadowhook_get_errno();
        log_hook_failure(request.symbol, error_number);
        // 查重类错误说明入口已被改写过（很可能是本项目另一次安装，或同一入口的别名
        // 符号）。这种地址绝不能把 dlsym 入口当原始实现发布——转发会跳回自己。这里
        // 不能顺手 mark_inline_patched：本条安装并没有成功，记录由当初真正补上的那次
        // 负责。归 kHookedByOther 而不是 kAlreadyHooked：DUP 只说「入口已有代理」，没
        // 说链上那层是不是本模块的同一条替换实现，据此让 force_inline 走保底（如
        // phdr_hider 换用 __loader_ 地址）才安全。
        if (error_number == SHADOWHOOK_ERRNO_HOOK_DUP ||
            error_number == SHADOWHOOK_ERRNO_DUP ||
            error_number == SHADOWHOOK_ERRNO_HOOK_MULTI_DUP) {
            return InlineOutcome::kHookedByOther;
        }
        if (error_number == SHADOWHOOK_ERRNO_MODE_CONFLICT) {
            // 别的框架在此地址用了 UNIQUE 模式：入口不是原始字节，但也不是我们改的。
            return InlineOutcome::kHookedByOther;
        }
        return InlineOutcome::kFailed;
    }
    if (original == nullptr) {
        // multi 模式下 orig 为空说明库内部没建立代理链，转发会打到替换实现自己身上
        // （无限递归）。立刻撤销这次安装。
        shadowhook_unhook(stub);
        return InlineOutcome::kFailed;
    }
    if (original == request.target) {
        // 库把入口本身回填成 orig：入口确实被改写了，但没有任何可转发的目标。
        shadowhook_unhook(stub);
        return InlineOutcome::kHookedByOther;
    }

    // 先发布原始实现再算成功：替换函数可能在任何线程上立刻被调用。
    if (request.publish != nullptr) {
        request.publish(reinterpret_cast<dobby_dummy_func_t>(original),
                        request.context);
    }
    return InlineOutcome::kInstalled;
}

}  // namespace box::hook
