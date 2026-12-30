/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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
