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
            LOGW("hook inline: %s: island memory exhausted (%d - %s); "
                 "fall back to the PLT leg or drop this hook",
                 symbol, error_number, message);
            break;
        case SHADOWHOOK_ERRNO_HOOK_DUP:
        case SHADOWHOOK_ERRNO_DUP:
            // 同一地址 + 同一替换实现已装过（multi 模式返回 DUP），视为已生效。
            LOGD("hook inline: %s already hooked (%d - %s)", symbol, error_number,
                 message);
            break;
        case SHADOWHOOK_ERRNO_MODE_CONFLICT:
            // 该地址已有别的框架用 unique 模式下了 hook，多模式不能共存。强行安装会把
            // 别人的代理从链上摘掉，只能放弃。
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

        // 默认模式选 MULTI：SHARED 要求替换函数用 SHADOWHOOK_POP_STACK() 等宏清理帧栈，
        // 本项目不调用；MULTI 不需要清理，且能与其它框架的 shared/multi 代理共存。默认
        // 模式只影响不带 flags 的 API，我们每次安装都显式带 SHADOWHOOK_HOOK_WITH_MULTI_MODE。
        // 重复 init 安全：只认第一次。
        const int status = shadowhook_init(SHADOWHOOK_MODE_MULTI, debug);
        if (status != 0) {
            // ShadowHook 2.0.1 头文件声明了 shadowhook_get_init_errno()，但 AAR 里的
            // libshadowhook.so 没导出它；初始化错误已由 init 写入 errno。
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
        LOGW("hook inline: %s installed without an original address; rolling back",
             request.symbol);
        shadowhook_unhook(stub);
        return InlineOutcome::kFailed;
    }
    if (original == request.target) {
        // 库把入口本身回填成 orig：入口确实被改写了，但没有任何可转发的目标。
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
