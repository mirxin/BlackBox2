#include "bytehook_backend.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <atomic>
#include <mutex>
#include <new>

#include <bytehook.h>
#include <shadowhook.h>

#include "hook/self_libraries.h"
#include "hook/shadowhook/shadowhook_backend.h"
#include "log.h"

namespace box::hook {
namespace {

std::once_flag g_init_once;
std::atomic<bool> g_ready{false};

// ByteHook 的 hooked 回调是异步的（安装后每个新加载的 ELF 都会再触发一次），回调
// 参数必须活到进程结束，故这条记录故意不释放 —— 与 preload 的 registry、libc::Installer
// 的 RawSink 同一套约定。
struct TaskRecord {
    const char *symbol = nullptr;
    std::atomic<size_t> patched{0};   // 已成功改写的 GOT 项数量（status == OK 的回调次数）。
    // 放行给 ByteHook 的候选调用者数量，用于区分两种 patched == 0：
    //   candidates == 0 -> 还没遇到该打补丁的 so（正常，长期任务后续补上）；
    //   candidates >  0 -> 有候选但一个 GOT 都没改（被调用者解析失败，需重试）。
    std::atomic<size_t> candidates{0};
};

bool debug_enabled() {
    const char *value = getenv("BOX_HOOK_DEBUG");
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

// 调用者路径是否允许打补丁（只在 kPltScopeAll == false 时使用）。
// 判据与 syscall 模块的 is_app_so_path() 保持一致：绝对路径、.so 或 .so.N 结尾、
// 不在系统目录、不在框架自有目录、不是我们注入的库。这里单独实现一份以保持 hook/
// 不反向依赖 syscall/（见 syscall/syscall_scan.cpp 的同名逻辑，两边要一起改）。
bool caller_is_guest_so(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return false;
    }

    // 去掉 " (deleted)" 尾巴：已被替换/删除的映射仍应参与判断。
    // 缓冲放 thread_local 而非栈上：本函数在 linker 的 dlopen 路径里被回调
    // （ShadowHook 的 call_constructors 代理内），那条路径可用栈不大，且 PATH_MAX 就
    // 4KB。与本项目其它「大缓冲不上栈」的地方保持一致。
    thread_local char normalized[PATH_MAX];
    const char *deleted = strstr(path, " (deleted)");
    const size_t keep =
        deleted != nullptr ? static_cast<size_t>(deleted - path) : strlen(path);
    if (keep == 0 || keep + 1 > sizeof(normalized)) {
        return false;
    }
    memcpy(normalized, path, keep);
    normalized[keep] = '\0';

    // 后缀判据与 syscall/syscall_scan.cpp 的 path_has_shared_object_suffix 一致：
    // 只接受 foo.so 与 foo.so.N(.N)；".so" 只是文件名一部分的不算（如 libfoo.so.bak）。
    {
        const char *dot = strstr(normalized, ".so");
        if (dot == nullptr) {
            return false;
        }
        const char *cursor = dot + 3;
        if (*cursor != '\0') {
            if (*cursor != '.') {
                return false;
            }
            for (++cursor; *cursor != '\0'; ++cursor) {
                if ((*cursor < '0' || *cursor > '9') && *cursor != '.') {
                    return false;
                }
            }
        }
    }

    static const char *const kSystemPrefixes[] = {
        "/apex/", "/system/", "/system_ext/", "/vendor/", "/product/", "/odm/",
        "/oem/",  "/bionic/", "/data/asan/", "/data/nativetest/",
        "/data/nativetest64/", "/data/local/tmp/", "/sbin/", "/bin/", "/lib/",
        "/lib64/", "/usr/lib/", "/usr/lib64/",
    };
    for (const char *prefix : kSystemPrefixes) {
        if (strncmp(normalized, prefix, strlen(prefix)) == 0) {
            return false;
        }
    }

    // 框架自有目录：插件缓存、虚拟系统镜像、访客 shim。
    static const char *const kOwnedDirectories[] = {
        "/virtual/cache/", "/virtual/system/", "/files/.shim/",
    };
    for (const char *directory : kOwnedDirectories) {
        if (strstr(normalized, directory) != nullptr) {
            return false;
        }
    }

    const char *slash = strrchr(normalized, '/');
    return !is_self_library(slash != nullptr ? slash + 1 : normalized);
}

void hooked_callback(bytehook_stub_t /*stub*/, int status_code,
                     const char *caller_path_name, const char *sym_name,
                     void * /*new_func*/, void *prev_func, void *arg) {
    auto *record = static_cast<TaskRecord *>(arg);
    switch (status_code) {
        case BYTEHOOK_STATUS_CODE_OK:
            record->patched.fetch_add(1, std::memory_order_relaxed);
            // LOGD("hook plt: %s <- %s", sym_name,
            //      caller_path_name != nullptr ? caller_path_name : "?");
            break;
        case BYTEHOOK_STATUS_CODE_ORIG_ADDR:
            // MANUAL 模式下 ByteHook 在改写 GOT 之前把原地址递过来。本项目的原始实现
            // 来自调用方 dlsym 结果（更可靠，不依赖链接器次序），这里只记录。
            // LOGD("hook plt: %s orig=%p from %s", sym_name, prev_func,
            //      caller_path_name != nullptr ? caller_path_name : "?");
            break;
        default:
            // NOSYM / READ_ELF 对 hook_all、hook_partial 是常态（该 ELF 没引用这个
            // 符号），bytehook 自己会吞掉；其余状态码才是真问题。
            if (status_code != BYTEHOOK_STATUS_CODE_NOSYM &&
                status_code != BYTEHOOK_STATUS_CODE_READ_ELF) {
                LOGW("hook plt: %s <- %s failed: %d", sym_name,
                     caller_path_name != nullptr ? caller_path_name : "?", status_code);
            }
            break;
    }
}

bool caller_allowed(const char *caller_path_name, void *arg) {
    auto *record = static_cast<TaskRecord *>(arg);
    if (caller_path_name == nullptr || caller_path_name[0] == '[') {
        return false;  // [vdso] / [anon:...]
    }
    if (!caller_is_guest_so(caller_path_name)) {
        return false;
    }
    record->candidates.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool ensure_initialized() {
    std::call_once(g_init_once, [] {
        const bool debug = debug_enabled();

        // 必须先初始化 ShadowHook：ByteHook 用它的 dl-init / dl-fini 回调监视新加载
        // 的 ELF，而那些回调只有 sh_linker_init() 把 soinfo::call_constructors /
        // call_destructors 挂上后才会真正触发。纯 native 场景没人替我们调它（只有
        // Java 层 ByteHook.init() 会）。
        // 走 shadowhook_prepare() 而非直接 shadowhook_init()：inline 后端也需同一
        // 初始化，两处共用一个 call_once，谁先调谁完成，另一边复用。ShadowHook 只认
        // 第一次 init，重复调用安全。
        // 这里不关心默认模式：ByteHook 只用它的 linker 监视，模式不影响。
        if (!shadowhook_prepare()) {
            LOGE("hook backend: shadowhook_init failed; PLT hook disabled");
            return;
        }

        // MANUAL 模式：GOT 槽直接改成 new_func，原始实现经 hooked 回调（ORIG_ADDR）
        // 交出。AUTOMATIC 转发走 ByteHook 自己的 per-thread 帧栈，要求每个替换函数
        // 都 BYTEHOOK_STACK_SCOPE()，与本项目「从 HookSlot 取原始地址转发」不兼容。
        const int status = bytehook_init(BYTEHOOK_MODE_MANUAL, debug);
        if (status != BYTEHOOK_STATUS_CODE_OK) {
            LOGE("hook backend: bytehook_init failed: %d", status);
            return;
        }
        if (bytehook_get_mode() != BYTEHOOK_MODE_MANUAL) {
            // 进程里已经有人用其它模式初始化过 ByteHook（Java 层或另一个模块）。
            // 那种模式下 GOT 里写的是 hub trampoline，替换函数必须自己压/弹帧栈，
            // 我们不做这件事，继续装只会把帧栈撑满，因此在 PLT 侧整体退让。
            LOGW("hook backend: bytehook already initialized in %s mode; "
                 "PLT hook disabled",
                 bytehook_get_mode() == BYTEHOOK_MODE_AUTOMATIC ? "automatic"
                                                                : "unknown");
            return;
        }

        // 永远不要给自己打补丁：ByteHook / ShadowHook 自己也在用 GOT，而 libvmpreload
        // 是我们的 hook 实现本体，把它的 GOT 换掉等于自己调自己。
        // 传 basename 即可：bh_linker_elf_is_match() 在 64 位上对不含 '/' 的名字用
        // ends_with 匹配，同一份库解包到不同目录（APK 的 lib 目录、/files/.shim/）
        // 都会被一并忽略。返回 0 才算成功，非 0 都是 IGNORE(25)。
        for (const char *library : kSelfLibraries) {
            const int r = bytehook_add_ignore(library);
            if (r != 0) {
                LOGW("hook backend: bytehook_add_ignore(%s) failed: %d", library, r);
            }
        }

        g_ready.store(true, std::memory_order_release);
        LOGI("hook backend: bytehook %s ready (manual mode, scope=%s)",
             bytehook_get_version(), plt_scope_all() ? "all-elfs" : "guest-so");
    });
    return g_ready.load(std::memory_order_acquire);
}

bytehook_stub_t create_task(TaskRecord *record, const HookInstall &request) {
    if (request.replacement == nullptr || record->symbol == nullptr) {
        return nullptr;
    }
    void *replacement = reinterpret_cast<void *>(request.replacement);
    if constexpr (config::kPltScopeAll) {
        // 全部 ELF：已加载的 + 以后加载的。callee 传 nullptr 也能工作，但传上更保险
        // —— ByteHook 会校验 GOT 旧值确实指向该库导出的同一函数，避免把「同名但不是
        // 这个库」的槽改掉。
        return bytehook_hook_all(request.callee, record->symbol, replacement,
                                 &hooked_callback, record);
    } else {
        // 只给访客 so 打补丁：长期任务，每个新加载的 ELF 都会过一次 filter。
        return bytehook_hook_partial(&caller_allowed, record, request.callee,
                                     record->symbol, replacement, &hooked_callback,
                                     record);
    }
}

}  // namespace

bool bytehook_ready() noexcept {
    return g_ready.load(std::memory_order_acquire);
}

bool bytehook_prepare() noexcept {
    return ensure_initialized();
}

size_t bytehook_install(const HookInstall &request, bool *registered) noexcept {
    if (registered != nullptr) {
        *registered = false;
    }
    if (!ensure_initialized()) {
        return 0;
    }

    auto *record = new (std::nothrow) TaskRecord();
    if (record == nullptr) {
        LOGE("hook plt: out of memory for %s", request.symbol);
        return 0;
    }
    record->symbol = request.symbol;

    bytehook_stub_t stub = create_task(record, request);

    // 被调用者名字没能解析出导出地址时，ByteHook 会把整个 task 丢掉（bh_task_check_pre_hook
    // 返回 -1），现象是「有候选调用者，却一个 GOT 都没改」。这时去掉被调用者限定重试
    // 一次：符号名本身仍能定位 GOT 槽，只是少了「这个槽确实指向 libc」的校验。访客
    // 进程的 linker namespace 下偶尔会走到这条路径。
    if (stub != nullptr && request.callee != nullptr &&
        record->patched.load(std::memory_order_relaxed) == 0 &&
        record->candidates.load(std::memory_order_relaxed) > 0) {
        LOGW("hook plt: %s not found in %s; retrying without callee restriction",
             request.symbol, request.callee);
        bytehook_unhook(stub);

        // 计数清零，让后面的日志反映重试这一轮的真实结果。
        record->patched.store(0, std::memory_order_relaxed);
        record->candidates.store(0, std::memory_order_relaxed);

        HookInstall retry_request = request;
        retry_request.callee = nullptr;
        bytehook_stub_t retry = create_task(record, retry_request);
        if (retry != nullptr) {
            stub = retry;
        } else {
            LOGE("hook plt: %s retry failed", request.symbol);
            return 0;
        }
    }

    if (stub == nullptr) {
        LOGE("hook plt: unable to register task for %s", request.symbol);
        return 0;
    }
    if (registered != nullptr) {
        *registered = true;
    }

    const size_t patched = record->patched.load(std::memory_order_relaxed);
    // if (patched == 0) {
    //     // 很常见：访客 so 还没 dlopen 进来，长期任务会在加载时补上。
    //     LOGD("hook plt: %s registered (%zu candidate caller(s), patched 0 so far)",
    //          request.symbol, record->candidates.load(std::memory_order_relaxed));
    // } else {
    //     LOGD("hook plt: %s patched %zu got slot(s)", request.symbol, patched);
    // }

    // 原始实现由调用方 dlsym 得到（见 libc::Installer::resolve）：它就是这个库导出的
    // 入口，比从 GOT 里读旧值更可靠 —— 旧值取决于链接器解析顺序，且在「同一符号被
    // 别的框架先改过」时会指到别人的代理函数。
    //
    // 调用方在入口可能已被改写时会把 publish 置空（见 hook_backend.cpp 的 install_plt）。
    // 这里再兜一层：发布结果等于替换实现本身就一定不是「原始实现」，转发即自递归。
    if (request.publish != nullptr) {
        if (request.target == nullptr) {
            LOGW("hook plt: %s has no resolved address; replacements fall back to "
                 "the raw syscall path",
                 request.symbol);
        } else if (request.target == reinterpret_cast<void *>(request.replacement)) {
            LOGE("hook plt: %s: refusing to publish the replacement itself as the "
                 "original implementation",
                 request.symbol);
        } else {
            request.publish(reinterpret_cast<dobby_dummy_func_t>(request.target),
                            request.context);
        }
    }

    return patched;
}

}  // namespace box::hook
