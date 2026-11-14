#ifndef BOX_HOOK_LSPLT_LSPLT_BACKEND_H
#define BOX_HOOK_LSPLT_LSPLT_BACKEND_H

#include "hook/hook_backend.h"

// LSPlt PLT/GOT 后端：没有 dl-init 监视，靠 syscall_hook 的加载观察者补登记；
// 按 (dev, inode) 定位 ELF，callee 与 backup 都不使用。
namespace box::hook {

bool lsplt_prepare() noexcept;

bool lsplt_install(const HookInstall &request, bool *registered) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_LSPLT_LSPLT_BACKEND_H
