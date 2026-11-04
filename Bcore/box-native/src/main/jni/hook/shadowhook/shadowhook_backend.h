#ifndef BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
#define BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H

#include "hook/hook_backend.h"

// bytedance/android-inline-hook（ShadowHook）inline 后端。
//
// 与 Dobby 后端做同一件事：改写目标函数入口头几个字节跳进替换实现；原始实现由
// ShadowHook 的 trampoline 提供。作用范围同样是进程级的（PLT 跳转、库内直接 bl、
// dlsym 得到的函数指针都能拦住）。
//
// 两者差别（选择依据）：
//   * ShadowHook 自带 linker 监视与 island 内存池，arm64 上只在入口写一条 4 字节
//     相对跳转，由 island 里的绝对跳转做二级跳。对被 hook 函数长度要求比 Dobby 宽松
//     （Dobby 需 12/16 字节，短函数会被 has_room_for_patch 拒绝）。
//   * 代价是每个 ELF 的 island 空间有限（4KB 页约 256 点、16KB 页约 1024 点），空间
//     耗尽后安装失败并返回 errno 40/41/42。
//
// 模式固定为 SHADOWHOOK_HOOK_WITH_MULTI_MODE：
//   * SHARED 模式要求每个替换函数返回前调用 SHADOWHOOK_POP_STACK() / SHADOWHOOK_STACK_SCOPE()
//     清理它自己的 per-thread 帧栈。本项目的 hooked_* 统一经 HookSlot 里的原始地址
//     转发（io/hook_call.h），不会调用这些宏；漏调的直接后果是「替换实现只执行一次，
//     之后 hub 判定为重入并直接走真实函数」，静默失效。
//   * MULTI 模式不要求清理帧栈，且可与进程里其它框架的 shared/multi 代理共存；代价是
//     不再自动防循环递归 —— 本项目本就用 HookSlot 转发原函数，不依赖它的重入保护。
//   * 不用 UNIQUE：同一地址只能被 hook 一次，且不能与 shared/multi 代理共存，在宿主
//     进程这种「别人也可能 hook」的环境里太容易冲突。
namespace box::hook {

// 进程级初始化（shadowhook_init）。幂等：ShadowHook 只认第一次初始化，之后重复调用
// 直接返回第一次的结果 —— 故与 ByteHook 后端共用同一个 libshadowhook 是安全的，两边
// 谁先调都行。
bool shadowhook_prepare() noexcept;

// 后端是否已经成功初始化。
bool shadowhook_ready() noexcept;

// 用 ShadowHook 安装一个 inline hook，成功时通过 request.publish 交回原始实现。
//
// 返回值区分「装上了」与「这个入口本来就已经是改写状态」：后者（multi 模式下的
// DUP / MODE_CONFLICT、或库把入口地址本身回填成 orig_addr）绝对不能把 dlsym 地址当
// 原始实现发布 —— 入口已是跳转，转发会跳回替换实现自己，无限递归。
InlineOutcome shadowhook_install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
