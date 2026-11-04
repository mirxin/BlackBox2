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
// SHADOWHOOK_ERRNO_*，这里只对「安装失败后应该怎么处理」有区别的几类单独说明，其余
// 统一打 errmsg。
void log_hook_failure(const char *symbol, int error_number) {
    const char *message = shadowhook_to_errmsg(error_number);
    switch (error_number) {
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_EXIT:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_ENTER:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_REWRITE:
            // 该 ELF 的 island 内存池（arm64 上存放二级绝对跳转的近地址空间）已耗尽。
            // 4KB 页时每个 ELF 约 256 个 hook 点，16KB 页约 1024 个。这是库的容量上限，
            // 非配置错误：调用方应降级到 PLT 腿，或对非必须 hook 点直接放弃。
            LOGW("hook inline: %s: island memory exhausted (%d - %s); "
                 "fall back to the PLT leg or drop this hook",
                 symbol, error_number, message);
            break;
        case SHADOWHOOK_ERRNO_HOOK_DUP:
        case SHADOWHOOK_ERRNO_DUP:
            // 同一地址 + 同一替换实现已装过（multi 模式返回 DUP）。调用方重复安装同一
            // hook，视为已生效。
            LOGD("hook inline: %s already hooked (%d - %s)", symbol, error_number,
                 message);
            break;
        case SHADOWHOOK_ERRNO_MODE_CONFLICT:
            // 该地址上已有别的框架用 unique 模式下了 hook。ShadowHook 不允许 unique 与
            // multi 共存，这里只能放弃 —— 强行安装会把别人的代理从链上摘掉。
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
        //   * SHARED 要求每个替换函数返回前执行 SHADOWHOOK_POP_STACK() /
        //     SHADOWHOOK_STACK_SCOPE()，本项目的 hooked_* 统一从 HookSlot 取原始地址
        //     转发，不调用这些宏；漏调的后果是替换实现只生效一次，之后 hub 判定重入
        //     并直接走真实函数。
        //   * MULTI 不需要清理帧栈，且允许与进程里其它框架的 shared/multi 代理共存。
        // 「默认模式」只影响不显式带 flags 的 API；我们每次安装都显式带
        // SHADOWHOOK_HOOK_WITH_MULTI_MODE，所以即使 ByteHook 后端先把它 init 成 SHARED
        // （它也需要 linker 监视），这里的安装仍走 MULTI。
        // 重复 init 安全：ShadowHook 只认第一次，之后直接返回那次的结果。
        const int status = shadowhook_init(SHADOWHOOK_MODE_MULTI, debug);
        if (status != 0) {
            // ShadowHook 2.0.1 的头文件声明了 shadowhook_get_init_errno()，但 AAR
            // 中的 libshadowhook.so 没有导出它。初始化错误已由 init 写入 errno。
            const int error_number = shadowhook_get_errno();
            LOGE("hook backend: shadowhook_init failed: %d - %s", error_number,
                 shadowhook_to_errmsg(error_number));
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

    // 直接用 dlsym 出来的地址，不走 shadowhook_hook_sym_name()：
    //   * hook_sym_name 内部要重新 dlopen/dlsym 一遍（符号在 .symtab 里时还要读文件、
    //     必要时解压 .gnu_debugdata），而我们已经有地址了；
    //   * 调用方给的 callee 在访客的 linker namespace 下不一定能按名字查到，按地址安装
    //     不受 namespace 影响。
    // orig_addr 在 multi 模式下是必需参数：ShadowHook 用它维护代理链。本项目的 HookSlot
    // 只认第一次发布，所以即使将来有别人在同一地址再加一层代理，我们转发到的也是
    // 「我们安装时」的下一层，语义与 Dobby 腿一致。
    void *original = nullptr;
    void *stub = shadowhook_hook_func_addr_2(
        request.target, reinterpret_cast<void *>(request.replacement), &original,
        SHADOWHOOK_HOOK_WITH_MULTI_MODE);
    if (stub == nullptr) {
        const int error_number = shadowhook_get_errno();
        log_hook_failure(request.symbol, error_number);
        // 查重类错误说明入口已经被改写过（很可能是本项目的另一次安装，或者同一入口的
        // 别名符号）。这种地址上绝不能把 dlsym 入口当原始实现发布出去 —— 那会让替换
        // 实现转发时跳回自己，无限递归。所以按「入口已不是原始实现」上报，而不是
        // 「失败」。注意这里**不能**顺手 mark_inline_patched：这条安装并没有成功，记录
        // 由当初真正补上的那次安装负责（install() 会用它决定 entry_rewritten）。
        //
        // 为什么归 kHookedByOther 而不是 kAlreadyHooked：DUP 只说明「这个入口已有代理」，
        // 没说明链上那一层是不是本模块的同一条替换实现。kAlreadyHooked 的语义是「确定
        // 是我们自己的」，据此可以让 force_inline 点跳过保底；DUP 给不出这个保证，必须
        // 归到「不是我们改的」，让 force_inline 仍走保底路径（例如 phdr_hider 换用
        // __loader_ 地址）。对我们自己的重复安装，install() 的补丁记录已经能判定。
        if (error_number == SHADOWHOOK_ERRNO_HOOK_DUP ||
            error_number == SHADOWHOOK_ERRNO_DUP ||
            error_number == SHADOWHOOK_ERRNO_HOOK_MULTI_DUP) {
            return InlineOutcome::kHookedByOther;
        }
        if (error_number == SHADOWHOOK_ERRNO_MODE_CONFLICT) {
            // 别的框架在这个地址上用了 UNIQUE 模式：入口不是原始字节，但也不是我们改的。
            return InlineOutcome::kHookedByOther;
        }
        return InlineOutcome::kFailed;
    }
    if (original == nullptr) {
        // multi 模式下 orig 为空说明库内部没有建立代理链，转发会打到替换实现自己身上
        // （无限递归）。立刻撤销这次安装让函数恢复原状。
        LOGW("hook inline: %s installed without an original address; rolling back",
             request.symbol);
        shadowhook_unhook(stub);
        return InlineOutcome::kFailed;
    }
    if (original == request.target) {
        // 库把入口本身回填成 orig：入口确实被改写了，但没有任何可转发的目标。
        // 撤销并明确告知调用方「入口已不可信」，让它别发布入口地址。
        LOGW("hook inline: %s: returned the entry itself as original; rolling back",
             request.symbol);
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
