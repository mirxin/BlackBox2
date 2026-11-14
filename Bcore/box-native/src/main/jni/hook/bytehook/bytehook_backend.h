#ifndef BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
#define BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H

#include <cstddef>

#include "hook/hook_backend.h"

// ByteHook PLT/GOT 后端（MANUAL）：登记即长期任务，新加载的 ELF 靠 ShadowHook 的 dl-init 监视自动补。
namespace box::hook {

bool bytehook_prepare() noexcept;

size_t bytehook_install(const HookInstall &request, bool *registered) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
