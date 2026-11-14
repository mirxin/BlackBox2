#ifndef BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
#define BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H

#include "hook/hook_backend.h"

// MULTI：入口只写 4 字节跳转，对短函数友好，但每 ELF 的 island 池有限（耗尽 → errno 40/41/42）。
// 不用 SHARED（要手清帧栈）与 UNIQUE（同址一次，宿主进程易冲突）。
namespace box::hook {

bool shadowhook_prepare() noexcept;

InlineOutcome shadowhook_install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_SHADOWHOOK_SHADOWHOOK_BACKEND_H
