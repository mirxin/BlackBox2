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
#ifndef BOX_EXEC_EXEC_H
#define BOX_EXEC_EXEC_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#include "hook/hook.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct box_exec_shim_paths {
    char library[PATH_MAX];
    char directory[PATH_MAX];
} box_exec_shim_paths_t;

typedef struct box_exec_env_request {
    char *const *envp;
    const char *guest_elf;
    bool inject_guest;
    const box_exec_shim_paths_t *shim;
} box_exec_env_request_t;

typedef enum box_exec_file_kind {
    BOX_EXEC_FILE_OTHER,
    BOX_EXEC_FILE_SCRIPT,
    BOX_EXEC_FILE_ELF,
} box_exec_file_kind_t;

typedef struct box_exec_file_info {
    box_exec_file_kind_t kind;
    char interpreter[256];
    char argument[256];
} box_exec_file_info_t;

char *const *box_exec_build_exec_env(const box_exec_env_request_t *request);
void box_exec_resolve_guest_shim(const char *self_path, box_exec_shim_paths_t *out);
bool box_exec_is_shim_directory_path(const char *path, const box_exec_shim_paths_t *shim);
void box_exec_inspect_exec_file(const char *path, box_exec_file_info_t *info);
bool box_exec_is_elf_file_fast(const char *path);
size_t box_exec_read_elf_runpath_into(const char *path, char *out, size_t capacity);

extern box_hook_slot_t g_exec_execve;

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]);
void box_exec_prepare_hook(void);
void box_exec_preload_init(void);

#ifdef __cplusplus
}
#endif

#endif
