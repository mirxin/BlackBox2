#ifndef BOX_HOOK_BACKENDS_H
#define BOX_HOOK_BACKENDS_H

#include <stdbool.h>
#include <stddef.h>

#include "hook/hook.h"

#ifdef __cplusplus
extern "C" {
#endif

size_t box_hook_dobby_patch_size(const void *from, const void *to);
bool box_hook_dobby_has_room(const void *target, size_t patch_size);
box_hook_inline_outcome_t box_hook_dobby_install(const box_hook_install_t *request);

bool box_hook_shadowhook_prepare(void);
box_hook_inline_outcome_t box_hook_shadowhook_install(const box_hook_install_t *request);

bool box_hook_bytehook_prepare(void);
size_t box_hook_bytehook_install(const box_hook_install_t *request, bool *registered);

bool box_hook_lsplt_prepare(void);
bool box_hook_lsplt_install(const box_hook_install_t *request, bool *registered);
void box_hook_lsplt_batch_begin(void);
void box_hook_lsplt_batch_end(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HOOK_BACKENDS_H
