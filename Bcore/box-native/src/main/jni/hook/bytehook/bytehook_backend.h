#ifndef BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
#define BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H

#include <cstddef>

#include "hook/hook_backend.h"

// ByteHook PLT/GOT 后端（MANUAL 模式）。登记一次即为长期任务，之后新加载的 ELF
// 由它自动补上（依赖 ShadowHook 的 dl-init 监视，故 prepare 里要先拉起来）。
namespace box::hook {

bool bytehook_prepare() noexcept;

// 返回已改写的 GOT 项数量；registered 表示长期任务是否登记成功。
size_t bytehook_install(const HookInstall &request, bool *registered) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
