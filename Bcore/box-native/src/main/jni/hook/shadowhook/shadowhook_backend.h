#ifndef BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
#define BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H

#include "hook/hook_backend.h"

// bytedance/android-inline-hook（ShadowHook）inline 后端：与 Dobby 做同一件事，
// 作用范围同样是进程级的。
//
// 与 Dobby 的差别（选择依据）：
//   * ShadowHook 自带 linker 监视与 island 内存池，arm64 上只在入口写一条 4 字节相对
//     跳转，由 island 里的绝对跳转做二级跳；对被 hook 函数长度要求比 Dobby 宽松
//     （Dobby 需 12/16 字节，短函数会被 has_room_for_patch 拒绝）。
//   * 代价是每个 ELF 的 island 空间有限（4KB 页约 256 点、16KB 页约 1024 点），耗尽后
//     安装失败并返回 errno 40/41/42。
//
// 模式固定为 SHADOWHOOK_HOOK_WITH_MULTI_MODE：
//   * SHARED 要求替换函数返回前用 SHADOWHOOK_POP_STACK() / SHADOWHOOK_STACK_SCOPE()
//     清理 per-thread 帧栈。本项目不经这些宏，漏调的后果是「替换实现只执行一次，
//     之后 hub 判定为重入并直接走真实函数」，静默失效。
//   * MULTI 不要求清理帧栈，且可与其它框架的 shared/multi 代理共存；代价是不再自动
//     防循环递归 —— 本项目本就用 HookSlot 转发原函数，不依赖它的重入保护。
//   * 不用 UNIQUE：同一地址只能 hook 一次且不能与其它模式共存，在宿主进程里太容易冲突。
namespace box::hook {

// 进程级初始化（shadowhook_init）。幂等：只认第一次初始化，故与 ByteHook 后端共用
// 同一个 libshadowhook 是安全的，谁先调都行。
bool shadowhook_prepare() noexcept;

// 后端是否已经成功初始化。
bool shadowhook_ready() noexcept;

// 用 ShadowHook 安装一个 inline hook，成功时通过 request.publish 交回原始实现。
//
// 返回值区分「装上了」与「入口本来已是改写状态」：后者（DUP / MODE_CONFLICT，或库把
// 入口地址本身回填成 orig_addr）绝不能把 dlsym 地址当原始实现发布 —— 入口已是跳转，
// 转发会跳回替换实现自己，无限递归。
InlineOutcome shadowhook_install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
