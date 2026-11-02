#ifndef BOX_HOOK_HOOK_BACKEND_H
#define BOX_HOOK_HOOK_BACKEND_H

#include <cstddef>

#include "dobby.h"
#include "hook/hook_config.h"

// hook 后端：把「拦截一个函数」抽象出来，具体机制由 hook/hook_config.h 里的
// 编译期常量选择。
//
// Dobby（inline）、ByteHook + ShadowHook（PLT/GOT）三个库**无条件**编译并链接，
// 常量只决定哪条腿真的会下 hook。切换方式：改 hook_config.h 的
//   box::hook::config::kEnableInlineHook
//   box::hook::config::kEnablePltHook
//   box::hook::config::kPltScopeAll
// 然后重新编译。详见 hook_config.h 里关于「为什么不做成构建参数」的说明。
//
// 默认两条腿都开（等价于旧的 both）：PLT 腿负责每个新加载的访客 so，inline 腿
// 补上「库内直接调用 / dlsym 指针 / 宿主自身」这些 GOT 改不到的地方。
namespace box::hook {

enum class Backend : int {
    kDobby = 0,     // 只有 inline
    kBytehook = 1,  // 只有 PLT/GOT
    kBoth = 2,      // inline + PLT/GOT
};

constexpr Backend backend() noexcept {
    if (!config::kEnablePltHook) {
        return Backend::kDobby;
    }
    return config::kEnableInlineHook ? Backend::kBoth : Backend::kBytehook;
}

// libc 批量安装器是否下 inline 补丁。
constexpr bool uses_inline_hook() noexcept {
    return config::kEnableInlineHook;
}

// 是否启用了 PLT/GOT 腿。
constexpr bool uses_plt_hook() noexcept {
    return config::kEnablePltHook;
}

// PLT 腿是否覆盖所有 ELF（含系统库与宿主），而不是只覆盖访客 so。
constexpr bool plt_scope_all() noexcept {
    return config::kPltScopeAll;
}

// "dobby" / "bytehook" / "both"，日志用。
const char *backend_name() noexcept;

// 把编译期后端配置打一行日志，preload 启动时调用一次。
void log_backend_config() noexcept;

// 进程级后端初始化（把 ShadowHook / ByteHook 拉起来）。
// 幂等；没有 PLT 腿时恒返回 true。返回 false 表示 PLT 腿不可用。
bool prepare() noexcept;

// 一次安装请求。
//
// symbol      符号名。inline 腿只用来打日志；PLT 腿靠它在调用者 ELF 的动态
//             符号表里定位 GOT 槽，必须是真实的导出名。
// callee      目标符号所在的库名，PLT 腿用它把 GOT 槽限定到「确实指向这个库」
//             的那些；nullptr 表示不限定。inline 腿忽略。
// target      已经 dlsym 出来的符号地址。inline 腿用它下补丁；PLT 腿用它在
//             成功后交付原始实现。
// replacement 替换实现，不能为空。
// publish     原始实现发布回调，安装成功后至少被调用一次；PLT 腿在后续每个
//             新 ELF 被加载时还会再调用。
// context     publish 的自定义参数。
// force_inline 只走 inline 腿（即使 PLT 腿也开着）。
//             用于「已知单个地址、必须进程级生效」的安装点：syscall 的 mprotect
//             钩子（要在访客授予可执行页时立刻扫一遍）、以及 hide 对
//             __loader_dl_iterate_phdr 的保底安装（libc 里只是一条 4 字节 b，
//             既装不下补丁也没有可用的 GOT 槽）。
// inline_already_installed
//             调用方已经对 target 这个地址下过 inline 补丁（同一地址的别名，
//             例如 stat/stat64）。据此跳过 inline 腿，避免重复打补丁。
struct HookInstall {
    const char *symbol = nullptr;
    const char *callee = "libc.so";
    void *target = nullptr;
    dobby_dummy_func_t replacement = nullptr;
    void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
    void *context = nullptr;
    bool force_inline = false;
    bool inline_already_installed = false;
};

struct InstallResult {
    // 至少一个调用点被换掉，并且原始实现已经通过 publish 交出去。
    bool installed = false;
    // inline 腿是否生效。
    bool inline_installed = false;
    // PLT 腿在本次安装中改写掉的 GOT 项数量（之后加载的 ELF 不再计入）。
    size_t plt_patched = 0;
    // PLT 腿是否成功登记了长期任务（继续覆盖未来加载的访客 so）。
    bool plt_registered = false;
};

// 按当前编译期后端安装一个 hook。
//
// 线程模型：可以并发调用；PLT 腿由 ByteHook 自己串行化，inline 腿由
// syscall 模块的 PatchGuard 串行化（需要的地方已经加了）。PLT 腿首次调用会
// 做一次进程级初始化（ShadowHook + ByteHook），失败时该腿安静地不生效，
// 日志里能看到原因。
InstallResult install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_BACKEND_H
