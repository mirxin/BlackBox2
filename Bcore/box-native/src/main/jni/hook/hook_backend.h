#ifndef BOX_HOOK_HOOK_BACKEND_H
#define BOX_HOOK_HOOK_BACKEND_H

#include "dobby.h"
#include "hook/hook_config.h"

// hook 分发器：「拦截一个函数」的抽象，后端由 hook_config.h 的编译期常量决定：
//   dobby_backend.cpp      inline（DobbyHook）
//   shadowhook_backend.cpp inline（ShadowHook，multi 模式）
//   bytehook_backend.cpp   PLT/GOT（ByteHook，MANUAL 模式）
//   lsplt_backend.cpp      PLT/GOT（LSPlt，按 inode 显式提交）
//
// kInlineFramework 必须配置（kDobby 或 kShadowhook 二选一，两者互斥）；kPltFramework
// 可以配置为 kNone。安装策略只有三条：
//   1. request.force_inline   → 只走 inline；
//   2. 配了 PLT 腿且装上了    → 只走 PLT；
//   3. 没配 PLT / PLT 没装上  → 走 inline。
// 两条腿不会在同一次安装里都落地。
namespace box::hook {

// 当前可用的腿（编译期常量）。
constexpr bool uses_inline_hook() noexcept {
    return config::kInlineFramework != config::InlineFramework::kNone;
}

constexpr bool uses_plt_hook() noexcept {
    return config::kPltFramework != config::PltFramework::kNone;
}

// 当前 inline 框架的名字，未启用时返回 "none"。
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

// 当前 PLT 框架的名字，未启用时返回 "none"。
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

// 把编译期后端配置打一行日志，preload 启动时调用一次。
void log_backend_config() noexcept;

// 进程级后端初始化。幂等。返回值只描述 PLT 腿是否就绪：没配 PLT 腿时返回 true，PLT
// 初始化失败返回 false，调用方应降级为纯 inline。副作用：inline 槽位选了 ShadowHook
// 时也会 shadowhook_init（幂等，与 ByteHook 后端共用同一个 call_once）。
bool prepare() noexcept;

// 一次安装请求。
//   symbol       : 符号名，PLT 腿靠它在调用者 ELF 动态符号表里定位 GOT 槽。
//   callee       : 目标库名，PLT 腿用它把 GOT 槽限定到确实指向该库的那些；nullptr
//                  不限定；inline 腿与 LSPlt 后端忽略（LSPlt 只按符号名定位）。
//   target       : 已 dlsym 出来的地址，两条腿都用它下 hook。
//   replacement  : 替换实现，不能为空。
//   publish      : 原始实现发布回调，成功后至少调用一次；PLT 腿在后续每个新 ELF 加载
//                  时还会再调用。
//   context      : publish 的自定义参数。
//   force_inline : 只走 inline 腿、不装 PLT，用于「已知单个地址、必须进程级生效」的点。
//
// 「同一地址只补一次」由分发器自己记录（hook_backend.cpp 的 g_entries）：入口是否已被
// 改写不能从配置或「别名符号」推断（别名只说明两符号同址，不代表上次补成功）。
// 同一 (symbol, callee) 不做去重：重复安装只会再登记一条 PLT 任务，不改 GOT。
struct HookInstall {
    const char *symbol = nullptr;
    const char *callee = "libc.so";
    void *target = nullptr;
    dobby_dummy_func_t replacement = nullptr;
    void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
    void *context = nullptr;
    bool force_inline = false;
};

// 一次 inline 安装的结局。必须与「入口当前是不是原始实现」分开表达：旧接口只返回
// bool，把「库报错」和「已装过但这次没拿到转发目标」混成 false，调用方于是让 PLT 腿
// 把已跳向替换实现的入口当原始实现发布 —— 替换实现一转发就跳回自己，无限递归
// （0.8.9 启动即 SIGSEGV 的实测成因）。
enum class InlineOutcome {
    // 没改写成功，入口按「仍是原始字节」处理。
    kFailed,
    // 本次改写成功，原始实现已通过 request.publish 交回。
    kInstalled,
    // 本项目的补丁早已落到这个入口（重复安装）：没有新的原始实现可发布，入口也确实
    // 已不是原始字节。
    kAlreadyHooked,
    // 入口已被别的框架或本项目另一条替换实现改写，调用方必须当作已不是原始实现。
    kHookedByOther,
};

// 按当前编译期配置安装一个 hook。true = 这个入口已被拦住。
//
// 为 true 不代表原始实现一定已交付（HookSlot 可能仍为空，替换实现退回裸 syscall）。
// 线程模型：可并发调用。PLT 腿由后端自己串行化（ByteHook 内部有锁，LSPlt 后端用
// 自己的 g_mutex），inline 腿由 syscall 模块的 PatchGuard 串行化，ShadowHook 内部也有
// 自己的锁。同一 target 重复 install 不会重复补 inline，第二次直接报成功。
bool install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_BACKEND_H
