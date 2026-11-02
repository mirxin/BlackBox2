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

// 进程级后端初始化。幂等。返回值只描述 **PLT 腿** 是否就绪：没配 PLT 腿时返回
// true（inline 腿无需调用方额外做事）；PLT 初始化失败时返回 false，调用方应降级为
// 纯 inline（若 inline 也没配，hook 整体不可用，只剩 force_inline 的点）。
// 副作用：inline 槽位选了 ShadowHook 时也会做一次 shadowhook_init（幂等，与
// ByteHook 后端共用同一个 call_once）。
bool prepare() noexcept;

// 一次安装请求。
//   symbol       : 符号名。inline 腿只打日志；PLT 腿靠它在调用者 ELF 动态符号表里
//                  定位 GOT 槽，必须是真实导出名。
//   callee       : 目标库名，PLT 腿用它把 GOT 槽限定到「确实指向这个库」的那些；
//                  nullptr 不限定；inline 腿忽略。
//   target       : 已 dlsym 出来的地址，两条腿都用它下 hook。
//   replacement  : 替换实现，不能为空。
//   publish      : 原始实现发布回调，成功后至少调用一次；PLT 腿在后续每个新 ELF
//                   加载时还会再调用。
//   context      : publish 的自定义参数。
//   force_inline : 只走 inline 腿、不回退 PLT（即使 PLT 也开着）。用于「已知单个
//                   地址、必须进程级生效」的点：mprotect（访客授予可执行页时立刻
//                   扫一遍）、__loader_dl_iterate_phdr 的保底（libc 里只是一条 4
//                   字节 b，装不下补丁也没有 GOT 槽）。若 kInlineFramework 为 kNone
//                   会退回 Dobby —— 这几个点依赖进程级补丁，不能因默认只开 PLT 而
//                   静默失效。
// 「同一地址只补一次」由 install() 自己记录（g_inline_patched），调用方无需也不能
// 告诉它「补过了」—— 旧 inline_already_installed 标志只能表达「这是别名」、表达
// 不了「上次真补成功」，据此跳过会让失败过的补丁永不重试。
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
    bool installed = false;        // 至少一个调用点被换掉，且原始实现已通过 publish 交出去。
    bool inline_installed = false; // inline 腿在该地址上是否生效（本次装或复用既有补丁，都表示入口已是跳转）。
    size_t plt_patched = 0;        // PLT 腿本次改写掉的 GOT 项数量（之后加载的 ELF 不计入）。
    bool plt_registered = false;   // PLT 腿是否登记了长期任务（继续覆盖未来加载的访客 so）。
};

// 按当前编译期配置安装一个 hook。
//
// 线程模型：可并发调用。PLT 腿由 ByteHook 串行化，inline 腿由 syscall 模块的
// PatchGuard 串行化，ShadowHook 内部有自己的锁。PLT 首次调用会做一次进程级初始化
// （ShadowHook + ByteHook），失败时该腿安静不生效，日志可见。
// 「同一地址只下一次 inline 补丁」由本模块自己记录（g_inline_patched）：同一
// target 重复 install 不会重复补，第二次直接复用第一次的结果。
InstallResult install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_BACKEND_H
