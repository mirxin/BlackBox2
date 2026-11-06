#ifndef BOX_HOOK_HOOK_BACKEND_H
#define BOX_HOOK_HOOK_BACKEND_H

#include <cstddef>

#include "dobby.h"
#include "hook/hook_config.h"

// hook 分发器：「拦截一个函数」的抽象，后端由 hook_config.h 的编译期常量决定：
//   dobby_backend.cpp      inline（DobbyHook）
//   shadowhook_backend.cpp inline（ShadowHook，multi 模式）
//   bytehook_backend.cpp   PLT/GOT（ByteHook，MANUAL 模式）
// 两个 inline 后端由 kInlineFramework 互斥单选，PLT 后端由 kPltFramework 独立开关。
//
// 默认 PLT 为主、inline 兜底：普通符号只装 PLT，需要进程级生效的点由调用方用
// HookInstall::force_inline 点名（execve、mprotect、__loader_dl_iterate_phdr、
// getdents64）；PLT 没起来时整张表退回 inline。
namespace box::hook {

// 当前可用的腿（编译期常量）。
constexpr bool uses_inline_hook() noexcept {
    return config::kInlineFramework != config::InlineFramework::kNone;
}

constexpr bool uses_plt_hook() noexcept {
    return config::kPltFramework != config::PltFramework::kNone;
}

// 两条腿都配了，但不等于「每个符号都装两条腿」（见 install()）。
constexpr bool uses_both_legs() noexcept {
    return uses_inline_hook() && uses_plt_hook();
}

// force_inline 安装点实际用的 inline 框架。inline 腿为 kNone 时退回 Dobby：这些点
// 的正确性依赖进程级补丁，静默跳过会让路径翻译和反检测悄悄失效。与
// inline_backend_name() 的区别是后者只报告配置（纯 PLT 下返回 "none"）。
constexpr config::InlineFramework force_inline_framework() noexcept {
    return config::kInlineFramework == config::InlineFramework::kNone
               ? config::InlineFramework::kDobby
               : config::kInlineFramework;
}

// force_inline 安装点实际使用的 inline 框架名（纯 PLT 配置下为 "dobby"）。
constexpr const char *force_inline_backend_name() noexcept {
    return force_inline_framework() == config::InlineFramework::kShadowhook
               ? "shadowhook"
               : "dobby";
}

// PLT 腿是否覆盖所有 ELF（含系统库与宿主），而不是只覆盖访客 so。
constexpr bool plt_scope_all() noexcept {
    return config::kPltScopeAll;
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
        case config::PltFramework::kNone:
            break;
    }
    return "none";
}

// 当前配置的组合名，用 '+' 连接两个后端名（例如 "shadowhook+bytehook"）。日志用。
const char *backend_name() noexcept;

// 把编译期后端配置打一行日志，preload 启动时调用一次。
void log_backend_config() noexcept;

// 进程级后端初始化。幂等。返回值只描述 PLT 腿是否就绪：没配 PLT 腿时返回 true，PLT
// 初始化失败返回 false，调用方应降级为纯 inline。副作用：inline 槽位选了 ShadowHook
// 时也会 shadowhook_init（幂等，与 ByteHook 共用同一个 call_once）。
bool prepare() noexcept;

// 一次安装请求。
//   symbol       : 符号名，PLT 腿靠它在调用者 ELF 动态符号表里定位 GOT 槽。
//   callee       : 目标库名，PLT 腿用它把 GOT 槽限定到确实指向该库的那些；nullptr
//                  不限定；inline 腿忽略。
//   target       : 已 dlsym 出来的地址，两条腿都用它下 hook。
//   replacement  : 替换实现，不能为空。
//   publish      : 原始实现发布回调，成功后至少调用一次；PLT 腿在后续每个新 ELF 加载
//                  时还会再调用。
//   context      : publish 的自定义参数。
//   force_inline : 只走 inline 腿、不装 PLT，用于「已知单个地址、必须进程级生效」的点
//                  （kInlineFramework 为 kNone 时退回 Dobby）。
//
// 普通符号只装 PLT，PLT 未配置或登记失败才退回 inline。「同一地址只补一次」由
// install() 自己记录（g_inline_patched）：旧的 inline_already_installed 标志只表达
// 「这是别名」，表达不了「上次真补成功」，据此跳过会让失败过的补丁永不重试。
// 同一 (symbol, callee) 的重复安装也由 install() 去重（g_install_records）：同一替换
// 实现再装 → 复用结果并置 duplicate，不同替换实现 → 拒绝并置 conflict。没有这条去重
// 会静默创建第二个 ByteHook 任务（不改 GOT，只在回调报 GOT_VERIFY 失败），日志上
// 看不出来。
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
    // 入口已是改写状态且链上是我们自己（同址 + 同替换实现的重复安装）：没有新原始
    // 实现可发布，但入口确实已不是原始字节。
    kAlreadyHooked,
    // 入口已被别的框架或本项目另一条替换实现改写，调用方必须当作已不是原始实现。
    kHookedByOther,
};

// 结论是否表示「入口已经不是原始字节」。
constexpr bool entry_may_be_rewritten(InlineOutcome outcome) noexcept {
    return outcome != InlineOutcome::kFailed;
}

struct InstallResult {
    bool installed = false;        // 至少一条腿生效，且原始实现已通过 publish 交出去。
    bool inline_installed = false; // inline 腿在该地址上是否生效（本次装或复用既有补丁都算已改写）。
    size_t plt_patched = 0;        // PLT 腿本次改写掉的 GOT 项数量（之后加载的 ELF 不计入）。
    bool plt_registered = false;   // PLT 腿是否登记了长期任务（继续覆盖未来加载的访客 so）。

    // 同一 (symbol, callee) 已装过，本次复用上次结果、未重复下补丁（打一行 LOGW）。
    bool duplicate = false;
    // 同一 (symbol, callee) 已被另一个替换实现占用，本次被拒绝。谁赢取决于安装顺序，
    // 是必须人工判定的配置缺陷，宁可不生效也不要悄悄盖掉前一条。
    bool conflict = false;
    // 原始实现是否已交付（本次或之前那次）。PLT 腿在 patched == 0 或入口已被改写时
    // 可能什么都交付不出去，此时替换实现只能退回裸 syscall。
    bool published = false;
};

// 按当前编译期配置安装一个 hook。
//
// 顺序：force_inline 点只走 inline；普通符号先走 PLT，PLT 未配置或登记失败才退回。
// 线程模型：可并发调用。PLT 腿由 ByteHook 串行化，inline 腿由 syscall 模块的
// PatchGuard 串行化，ShadowHook 内部有自己的锁。PLT 首次调用会做进程级初始化
// （ShadowHook + ByteHook），失败时该腿安静不生效，日志可见。同一 target 重复
// install 不会重复补 inline，第二次直接复用第一次的结果。
InstallResult install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_BACKEND_H
