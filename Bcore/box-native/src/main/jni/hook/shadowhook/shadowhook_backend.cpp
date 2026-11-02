#include "shadowhook_backend.h"

#include <stdlib.h>

#include <atomic>
#include <mutex>

#include <shadowhook.h>

#include "log.h"

namespace box::hook {
namespace {

std::once_flag g_init_once;
std::atomic<bool> g_ready{false};

bool debug_enabled() {
    const char *value = getenv("BOX_HOOK_DEBUG");
    return value != nullptr && value[0] == '1' && value[1] == '\0';
}

// 把 ShadowHook 的错误码翻成一句人能读的日志。errno 表见 shadowhook.h 的
// SHADOWHOOK_ERRNO_*，这里只对「安装失败后应该怎么处理」有区别的几类单独说明，
// 其余统一打 errmsg。
void log_hook_failure(const char *symbol, int error_number) {
    const char *message = shadowhook_to_errmsg(error_number);
    switch (error_number) {
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_EXIT:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_ENTER:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_REWRITE:
            // 该 ELF 的 island 内存池（arm64 上存放二级绝对跳转的那块近地址
            // 空间）已耗尽。4KB 页时每个 ELF 平均约 256 个 hook 点，16KB 页约
            // 1024 个。这是库的容量上限，不是配置错误：调用方应降级到 PLT 腿，
            // 或者对非必须的 hook 点直接放弃。
            LOGW("hook inline: %s: island memory exhausted (%d - %s); "
                 "fall back to the PLT leg or drop this hook",
                 symbol, error_number, message);
            break;
        case SHADOWHOOK_ERRNO_HOOK_DUP:
        case SHADOWHOOK_ERRNO_DUP:
            // 同一地址 + 同一替换实现已经装过（multi 模式返回 DUP）。调用方
            // 重复安装同一个 hook，视为已经生效。
            LOGD("hook inline: %s already hooked (%d - %s)", symbol, error_number,
                 message);
            break;
        case SHADOWHOOK_ERRNO_MODE_CONFLICT:
            // 该地址上已经有别的框架用 unique 模式下了 hook。ShadowHook 不允许
            // unique 与 multi 共存，这里只能放弃 —— 强行安装会把别人的代理从
            // 链上摘掉。
            LOGW("hook inline: %s: a unique-mode hook already exists at this "
                 "address (%d - %s); skipping",
                 symbol, error_number, message);
            break;
        default:
            LOGE("hook inline: %s failed: %d - %s", symbol, error_number, message);
            break;
    }
}

}  // namespace

bool shadowhook_prepare() noexcept {
    std::call_once(g_init_once, [] {
        const bool debug = debug_enabled();

        // 默认模式选 MULTI：
        //   * SHARED 要求每个替换函数在返回前执行 SHADOWHOOK_POP_STACK() /
        //     SHADOWHOOK_STACK_SCOPE()，本项目的 hooked_* 统一从 HookSlot 取原始
        //     地址转发，不调用这些宏；漏调的后果是替换实现只生效一次，之后
        //     hub 判定重入并直接走真实函数。
        //   * MULTI 不需要清理帧栈，并且允许与进程里其它框架的 shared/multi
        //     代理共存。
        //
        // 「默认模式」只影响不显式带 flags 的 API；我们每次安装都显式带
        // SHADOWHOOK_HOOK_WITH_MULTI_MODE，所以即使 ByteHook 后端先把它 init 成
        // SHARED（它也需要 ShadowHook 的 linker 监视），这里的安装仍然走 MULTI。
        //
        // 重复 init 是安全的：ShadowHook 只认第一次，之后直接返回那一次的结果。
        const int status = shadowhook_init(SHADOWHOOK_MODE_MULTI, debug);
        if (status != 0) {
            LOGE("hook backend: shadowhook_init failed: %d - %s", status,
                 shadowhook_to_errmsg(shadowhook_get_init_errno()));
            return;
        }

        g_ready.store(true, std::memory_order_release);
        LOGI("hook backend: shadowhook %s ready (multi mode, enabled=%s)",
             shadowhook_get_version(),
             shadowhook_get_disable() ? "no" : "yes");
    });
    return g_ready.load(std::memory_order_acquire);
}

bool shadowhook_ready() noexcept {
    return g_ready.load(std::memory_order_acquire);
}

bool shadowhook_install(const HookInstall &request) noexcept {
    if (request.target == nullptr) {
        LOGE("hook inline: %s: symbol not found", request.symbol);
        return false;
    }
    if (request.replacement == nullptr) {
        LOGE("hook inline: %s: null replacement", request.symbol);
        return false;
    }
    if (!shadowhook_prepare()) {
        return false;
    }

    // 直接用 dlsym 出来的地址，不走 shadowhook_hook_sym_name()：
    //   * hook_sym_name 内部要重新 dlopen/dlsym 一遍（符号在 .symtab 里时还要读
    //     文件、必要时解压 .gnu_debugdata），而我们已经有地址了；
    //   * 调用方给的 callee 在访客的 linker namespace 下不一定能按名字查到，
    //     按地址安装不受 namespace 影响。
    //
    // orig_addr 在 multi 模式下是必需参数：ShadowHook 要用它维护代理链。本项目
    // 的 HookSlot 只认第一次发布，所以即使将来有别人在同一地址再加一层代理，
    // 我们转发到的也是「我们安装时」的下一层，语义与 Dobby 腿一致。
    void *original = nullptr;
    void *stub = shadowhook_hook_func_addr_2(
        request.target, reinterpret_cast<void *>(request.replacement), &original,
        SHADOWHOOK_HOOK_WITH_MULTI_MODE);
    if (stub == nullptr) {
        log_hook_failure(request.symbol, shadowhook_get_errno());
        return false;
    }
    if (original == nullptr) {
        // multi 模式下 orig 为空说明库内部没有建立代理链，转发会打到替换实现
        // 自己身上（无限递归）。立刻撤销这次安装，让函数恢复原状。
        LOGW("hook inline: %s installed without an original address; rolling back",
             request.symbol);
        shadowhook_unhook(stub);
        return false;
    }

    // 先发布原始实现再算成功：替换函数可能在任何线程上立刻被调用。
    if (request.publish != nullptr) {
        request.publish(reinterpret_cast<dobby_dummy_func_t>(original),
                        request.context);
    }
    return true;
}

}  // namespace box::hook
