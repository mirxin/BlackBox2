#ifndef BOX_HOOK_HOOK_BACKEND_H
#define BOX_HOOK_HOOK_BACKEND_H

#include "dobby.h"
#include "hook/hook_config.h"

// 安装策略：force_inline → 只走 inline；配了 PLT 且登记成功 → 只走 PLT；否则 → inline。
// 两条腿不会在同一次安装里都落地。
namespace box::hook {

constexpr bool uses_inline_hook() noexcept {
    return config::kInlineFramework != config::InlineFramework::kNone;
}

constexpr bool uses_plt_hook() noexcept {
    return config::kPltFramework != config::PltFramework::kNone;
}

constexpr const char *inline_backend_name() noexcept {
    switch (config::kInlineFramework) {
        case config::InlineFramework::kDobby:
            return "dobby";
        case config::InlineFramework::kShadowhook:
            return "shadowhook";
        case config::InlineFramework::kNone:
            break;
    }
    return "none";
}

constexpr const char *plt_backend_name() noexcept {
    switch (config::kPltFramework) {
        case config::PltFramework::kBytehook:
            return "bytehook";
        case config::PltFramework::kLsplt:
            return "lsplt";
        case config::PltFramework::kNone:
            break;
    }
    return "none";
}

void log_backend_config() noexcept;

// 进程级后端初始化，幂等。返回值只描述 PLT 腿：没配 PLT 时为 true。
bool prepare() noexcept;

struct HookInstall {
    const char *symbol = nullptr;    // PLT 腿靠它在调用者 ELF 里定位 GOT 槽
    const char *callee = "libc.so";  // 限定 GOT 槽指向哪个库；nullptr 不限定
    void *target = nullptr;          // 已 dlsym 出来的地址
    dobby_dummy_func_t replacement = nullptr;
    // PLT 腿在之后每个新 ELF 加载时还会再调一次。
    void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
    void *context = nullptr;
    bool force_inline = false;
};

// 「装没装上」与「入口是不是原始字节」必须分开：混成一个 bool 时 PLT 腿会把已跳向
// 替换实现的入口当原始实现发布，一转发就跳回自己。
enum class InlineOutcome {
    kFailed,          // 没改写成功，入口按原始字节处理
    kInstalled,       // 本次改写成功，原始实现已发布
    kAlreadyHooked,   // 我们的补丁早已在此入口，没有新的原始实现可发布
    kHookedByOther,   // 入口已被别的框架改写，不能当原始实现用
};

// true = 入口已被拦住（不代表原始实现已交付，HookSlot 可能仍为空）。可并发调用。
bool install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_BACKEND_H
