#ifndef BOX_HOOK_BACKENDS_H
#define BOX_HOOK_BACKENDS_H

#include <stdbool.h>
#include <stddef.h>

#include "hook/hook.h"

#ifdef __cplusplus
extern "C" {
#endif

// 四个后端库的薄封装。只由 hook_backend.c 调用，不是公共接口。

// Dobby：距离 < 4GB 用 [adrp,add,br] 共 12 字节，否则 16；必须与 Dobby 的
// GenerateNormalTrampolineBuffer 一致。
size_t box_hook_dobby_patch_size(const void *from, const void *to);

// 函数比补丁短时 Dobby 会写坏紧邻符号：Android 16 的 symlink 仅 12 字节，其后是
// sysconf，16 字节补丁压过去即 SIGILL。
bool box_hook_dobby_has_room(const void *target, size_t patch_size);

box_hook_inline_outcome_t box_hook_dobby_install(const box_hook_install_t *request);

// MULTI：入口只写 4 字节跳转，对短函数友好，但每 ELF 的 island 池有限。不用 SHARED
// （要手清帧栈）与 UNIQUE（同址一次，宿主进程易冲突）。
bool box_hook_shadowhook_prepare(void);
box_hook_inline_outcome_t box_hook_shadowhook_install(const box_hook_install_t *request);

// ByteHook PLT/GOT 后端（MANUAL）：登记即长期任务，新加载的 ELF 靠 ShadowHook 的
// dl-init 监视自动补。
bool box_hook_bytehook_prepare(void);
size_t box_hook_bytehook_install(const box_hook_install_t *request, bool *registered);

// LSPlt PLT/GOT 后端：无 dl-init 监视，靠 syscall 模块的加载观察者补登记；按
// (dev, inode) 定位，不用 callee。
bool box_hook_lsplt_prepare(void);
bool box_hook_lsplt_install(const box_hook_install_t *request, bool *registered);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HOOK_BACKENDS_H
