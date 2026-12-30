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
#ifndef BOX_HOOK_HOOK_H
#define BOX_HOOK_HOOK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#include "dobby.h"

#ifdef __cplusplus
extern "C" {
#endif

// 必须保持为 #define：hook_backend.c 用 #if 做编译期选择，enum 在 #if 中恒为 0。
#define BOX_HOOK_INLINE_NONE 0
#define BOX_HOOK_INLINE_DOBBY 1
#define BOX_HOOK_INLINE_SHADOWHOOK 2

#define BOX_HOOK_PLT_NONE 0
#define BOX_HOOK_PLT_BYTEHOOK 1
#define BOX_HOOK_PLT_LSPLT 2

typedef enum box_hook_inline_outcome {
    BOX_HOOK_INLINE_FAILED,
    BOX_HOOK_INLINE_INSTALLED,
    BOX_HOOK_INLINE_ALREADY_HOOKED,
    BOX_HOOK_INLINE_HOOKED_BY_OTHER,
} box_hook_inline_outcome_t;

#define BOX_HOOK_INLINE_FRAMEWORK BOX_HOOK_INLINE_DOBBY
#define BOX_HOOK_PLT_FRAMEWORK BOX_HOOK_PLT_LSPLT

#define BOX_HOOK_PLT_SCOPE_ALL true

#define BOX_HOOK_MAX_SEEN 512

typedef struct box_hook_slot {
    _Atomic(void *) fn;
} box_hook_slot_t;

#define BOX_HOOK_SLOT_INIT {0}

typedef struct box_hook_once {
    _Atomic int state;
} box_hook_once_t;

#define BOX_HOOK_ONCE_IDLE 0
#define BOX_HOOK_ONCE_INSTALLING 1
#define BOX_HOOK_ONCE_DONE 2

#define BOX_HOOK_ONCE_INIT {BOX_HOOK_ONCE_IDLE}

typedef struct box_hook_install {
    const char *symbol;
    const char *callee;
    void *target;
    dobby_dummy_func_t replacement;
    void (*publish)(dobby_dummy_func_t original, void *context);
    void *context;
    bool force_inline;
} box_hook_install_t;

typedef struct box_hook_spec {
    const char *symbol;
    void (*publish)(dobby_dummy_func_t original, void *context);
    dobby_dummy_func_t replacement;
    void *context;
    bool force_inline;
} box_hook_spec_t;

typedef struct box_hook_installer {
    const char *library;
    void *handle;
    bool system_library;
    void *seen[BOX_HOOK_MAX_SEEN];
    size_t seen_count;
    size_t installed_count;
} box_hook_installer_t;

bool box_hook_uses_inline(void);
bool box_hook_uses_plt(void);
const char *box_hook_inline_backend_name(void);
const char *box_hook_plt_backend_name(void);

void *box_hook_slot_get(const box_hook_slot_t *slot);
void *box_hook_slot_get2(const box_hook_slot_t *first, const box_hook_slot_t *second);
void box_hook_slot_publish(box_hook_slot_t *slot, void *fn);
bool box_hook_slot_available(const box_hook_slot_t *slot);

void box_hook_publish_to_slot(dobby_dummy_func_t original, void *context);

bool box_hook_once_begin(box_hook_once_t *once);
void box_hook_once_finish(box_hook_once_t *once);
bool box_hook_once_done(const box_hook_once_t *once);

box_hook_spec_t box_hook_make_spec(const char *symbol, dobby_dummy_func_t replacement,
                                   box_hook_slot_t *slot, bool force_inline);

bool box_hook_prepare(void);
void box_hook_log_config(void);

bool box_hook_install_request(const box_hook_install_t *request);
uint64_t box_hook_install_generation(void);

void box_hook_batch_begin(void);
void box_hook_batch_end(void);

void box_hook_installer_init(box_hook_installer_t *installer, const char *library);
void box_hook_installer_close(box_hook_installer_t *installer);
bool box_hook_installer_valid(const box_hook_installer_t *installer);
size_t box_hook_installer_installed_count(const box_hook_installer_t *installer);
bool box_hook_installer_hook(box_hook_installer_t *installer, const char *name,
                             dobby_dummy_func_t replacement, box_hook_slot_t *slot,
                             bool force_inline);
size_t box_hook_installer_install(box_hook_installer_t *installer, const box_hook_spec_t *specs,
                                  size_t count);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HOOK_HOOK_H
