#ifndef BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
#define BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H

#include "hook/hook_backend.h"

// ShadowHook inline 后端（MULTI 模式）。入口只写 4 字节跳转，对短函数友好；
// 代价是每个 ELF 的 island 池有限，耗尽后返回 errno 40/41/42。
// 不用 SHARED（要求替换实现手动清帧栈）与 UNIQUE（同址只能一次，宿主进程易冲突）。
namespace box::hook {

// 幂等。与 ByteHook 共用同一份 libshadowhook，谁先调都行。
bool shadowhook_prepare() noexcept;

InlineOutcome shadowhook_install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
