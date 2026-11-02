#ifndef BOX_HOOK_HOOK_BACKEND_H
#define BOX_HOOK_HOOK_BACKEND_H

#include <cstddef>

#include "dobby.h"
#include "hook/hook_config.h"

// hook 分发器：把「拦截一个函数」抽象出来，具体由哪个后端下 hook 由 hook_config.h
// 的编译期常量决定。
//
// 三个互相独立的实现，各自只做一件事：
//   dobby_backend.cpp         inline（DobbyHook）
//   shadowhook_backend.cpp    inline（ShadowHook，multi 模式）
//   bytehook_backend.cpp      PLT/GOT（ByteHook，MANUAL 模式）
// 两个 inline 后端互斥（都改写同一函数入口头几个字节），由 kInlineFramework 单选；
// PLT 后端由 kPltFramework 独立开关。三个库无条件链接进 libvmpreload.so，常量只
// 决定谁真的下 hook。
//
// 默认只开 PLT 腿：访客 so 的 GOT 槽全部覆盖，代价是拦不住库内直接调用与 dlsym
// 指针 —— 这类点由调用方用 HookInstall::force_inline 单独标记（execve、mprotect、
// __loader_dl_iterate_phdr）。
namespace box::hook {

// 当前实际可用的腿（由 hook_config.h 推出，编译期常量）。
constexpr bool uses_inline_hook() noexcept {
    return config::kInlineFramework != config::InlineFramework::kNone;
}

constexpr bool uses_plt_hook() noexcept {
    return config::kPltFramework != config::PltFramework::kNone;
}

// 两条腿都配置了：两条都装（inline 先，PLT 后）。
constexpr bool uses_both_legs() noexcept {
    return uses_inline_hook() && uses_plt_hook();
}

// force_inline 的安装点实际用的 inline 框架。
//
// 配置里 inline 腿为 kNone 时退回 Dobby：execve / mprotect / dl_iterate_phdr 的
// 正确性依赖「进程级补丁」，静默跳过会让路径翻译和反检测悄悄失效。它与
// inline_backend_name() 的区别在于后者只报告**配置**，所以纯 PLT 配置下这里返回
// kDobby 而 inline_backend_name() 返回 "none"。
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

// 当前配置的组合名：inline_backend_name() / plt_backend_name() 用 '+' 连起来，
// 例如 "bytehook"（默认）、"dobby+bytehook"、"shadowhook"、"none"。日志用。
const char *backend_name() noexcept;

// 把编译期后端配置打一行日志，preload 启动时调用一次。
void log_backend_config() noexcept;

// 进程级后端初始化。幂等。
//
// 返回值只描述 **PLT 腿** 是否就绪：
//   * 没配 PLT 腿 -> true（inline 腿不需要调用方额外做什么）；
//   * PLT 腿初始化失败 -> false，调用方应降级为纯 inline（若 inline 也没配，
//     hook 整体不可用，只剩 force_inline 的点）。
//
// 副作用：inline 槽位选了 ShadowHook 时这里也会做一次 shadowhook_init（幂等，
// 与 ByteHook 后端共用同一个 call_once）。
bool prepare() noexcept;

// 一次安装请求。
//
// symbol      符号名。inline 腿只用来打日志；PLT 腿靠它在调用者 ELF 的动态
//             符号表里定位 GOT 槽，必须是真实的导出名。
// callee      目标符号所在的库名，PLT 腿用它把 GOT 槽限定到「确实指向这个库」
//             的那些；nullptr 表示不限定。inline 腿忽略。
// target      已经 dlsym 出来的符号地址。两条腿都用它下 hook。
// replacement 替换实现，不能为空。
// publish     原始实现发布回调，安装成功后至少被调用一次；PLT 腿在后续每个
//             新 ELF 被加载时还会再调用。
// context     publish 的自定义参数。
// force_inline 只走 inline 腿、不回退到 PLT（即使 PLT 腿也开着）。
//             用于「已知单个地址、必须进程级生效」的安装点：syscall 的 mprotect
//             钩子（要在访客授予可执行页时立刻扫一遍）、以及 hide 对
//             __loader_dl_iterate_phdr 的保底安装（libc 里只是一条 4 字节 b，
//             既装不下补丁也没有可用的 GOT 槽）。
//             若 config::kInlineFramework 为 kNone，会退回 Dobby —— 这几个点
//             的行为依赖进程级补丁，不能因为「默认只开 PLT 腿」而静默失效。
//
// 「同一地址只补一次」由 install() 自己记录（见 hook_backend.cpp 的
// g_inline_patched），调用方不需要也不能告诉它「这个地址补过了」—— 以前的
// inline_already_installed 标志已被删掉：它只能表达「这是别名」，表达不了「上次
// 真的补成功了」，据此跳过会让失败过的补丁永远不再重试。
struct HookInstall {
    const char *symbol = nullptr;
    const char *callee = "libc.so";
    void *target = nullptr;
    dobby_dummy_func_t replacement = nullptr;
    void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
    void *context = nullptr;
    bool force_inline = false;
};

struct InstallResult {
    // 至少一个调用点被换掉，并且原始实现已经通过 publish 交出去。
    bool installed = false;
    // inline 腿在这个地址上是否生效（可能是本次装的，也可能是之前某次已经装好、
    // 本次只是复用 —— 两者都表示「入口现在是跳转指令」）。
    bool inline_installed = false;
    // PLT 腿在本次安装中改写掉的 GOT 项数量（之后加载的 ELF 不再计入）。
    size_t plt_patched = 0;
    // PLT 腿是否成功登记了长期任务（继续覆盖未来加载的访客 so）。
    bool plt_registered = false;
};

// 按当前编译期配置安装一个 hook。
//
// 线程模型：可以并发调用；PLT 腿由 ByteHook 自己串行化，inline 腿由
// syscall 模块的 PatchGuard 串行化（需要的地方已经加了），ShadowHook 内部也
// 有自己的锁。PLT 腿首次调用会做一次进程级初始化（ShadowHook + ByteHook），
// 失败时该腿安静地不生效，日志里能看到原因。
//
// 「同一地址只下一次 inline 补丁」由本模块自己记录（见 hook_backend.cpp 的
// g_inline_patched）：同一个 target 重复 install 不会重复补，第二次直接复用
// 第一次的结果。
InstallResult install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_BACKEND_H
