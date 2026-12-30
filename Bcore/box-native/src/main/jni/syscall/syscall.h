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
#ifndef BOX_SYSCALL_H
#define BOX_SYSCALL_H

#include <limits.h>
#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <dobby.h>

#include "common/containers.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct box_syscall_maps_entry {
    uintptr_t start;
    uintptr_t end;
    uint64_t offset;
    char perm[8];
    char path[PATH_MAX];
} box_syscall_maps_entry_t;

typedef struct box_syscall_memory_range_state {
    bool fully_mapped;
    bool all_executable;
    bool all_readable;
} box_syscall_memory_range_state_t;

typedef struct box_syscall_code_page_protection {
    uintptr_t page;
    int protection;
} box_syscall_code_page_protection_t;

typedef struct box_syscall_exec_range {
    uintptr_t start;
    uintptr_t end;
} box_syscall_exec_range_t;

typedef struct box_syscall_exec_range_list {
    box_syscall_exec_range_t *items;
    size_t count;
    size_t capacity;
} box_syscall_exec_range_list_t;

#define BOX_SYSCALL_EXEC_RANGE_LIST_INIT {NULL, 0, 0}

void box_syscall_exec_range_list_clear(box_syscall_exec_range_list_t *list);
bool box_syscall_exec_range_list_push(box_syscall_exec_range_list_t *list, uintptr_t start,
                                      uintptr_t end);

typedef void (*box_syscall_svc_observer_t)(void *site, DobbyRegisterContext *context);
typedef void (*box_syscall_library_load_observer_t)(const char *path);
typedef bool (*box_syscall_site_visitor_t)(const char *source, int syscall_number, void *site);
typedef bool (*box_syscall_maps_visitor_t)(const box_syscall_maps_entry_t *entry, void *context);

#define BOX_SYSCALL_MAX_SVC_OBSERVERS 16
#define BOX_SYSCALL_MASK_BITS 512
#define BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS 4

/* Default 0: the exec-mem observer is a no-op, so paying a full maps scan per mprotect(+X) is waste. */
#define BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK 0

pthread_mutex_t *box_syscall_patch_mutex(void);

typedef struct box_syscall_patch_guard {
    pthread_mutex_t *mutex;
} box_syscall_patch_guard_t;

void box_syscall_patch_guard_enter(box_syscall_patch_guard_t *guard);
void box_syscall_patch_guard_leave(box_syscall_patch_guard_t *guard);

bool box_syscall_for_each_maps_entry(box_syscall_maps_visitor_t visit, void *context);

const char *box_syscall_basename_of(const char *path);

const char *box_syscall_strip_deleted_suffix(const char *path, char *out, size_t capacity);

bool box_syscall_path_has_shared_object_suffix(const char *path);

bool box_syscall_is_system_library_path(const char *path);

bool box_syscall_is_app_so_path(const char *path);

bool box_syscall_is_worth_scanning(const char *requested_path);

bool box_syscall_query_memory_range(uintptr_t address, size_t length,
                                    box_syscall_memory_range_state_t *state);

size_t box_syscall_read_self_memory(uintptr_t address, void *out, size_t size);

size_t box_syscall_page_size_bytes(void);

bool box_syscall_is_syscall_instruction(uintptr_t address);

bool box_syscall_prepare_code_page_for_patch(uintptr_t address);

size_t box_syscall_capture_code_pages(uintptr_t address, size_t length,
                                      box_syscall_code_page_protection_t *out, size_t capacity);

void box_syscall_restore_code_pages(const box_syscall_code_page_protection_t *pages,
                                    size_t count);

void box_syscall_restore_code_pages_strict(const box_syscall_code_page_protection_t *pages,
                                           size_t count);

bool box_syscall_collect_exec_maps_ranges(const char *file_path,
                                          box_syscall_exec_range_list_t *out);

void box_syscall_collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                         const void *phdr, size_t phnum,
                                         box_syscall_exec_range_list_t *out);

bool box_syscall_collect_loaded_library_ranges(const char *path,
                                               box_syscall_exec_range_list_t *out);

bool box_syscall_is_library_linked(const char *path);

bool box_syscall_collect_main_executable_ranges(char *path_out, size_t path_capacity,
                                                box_syscall_exec_range_list_t *out);

int box_syscall_scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                                  box_syscall_site_visitor_t visitor, bool *aborted,
                                  bool require_executable);

int box_syscall_scan_exec_ranges(const char *source,
                                 const box_syscall_exec_range_list_t *ranges,
                                 box_syscall_site_visitor_t visitor);

int box_syscall_scan_loaded_library(const char *requested_path,
                                    box_syscall_site_visitor_t visitor);

int box_syscall_scan_main_executable(box_syscall_site_visitor_t visitor);

bool box_syscall_is_android_java_process(void);

int box_syscall_record_virtual_application_libraries(box_syscall_site_visitor_t visitor);

void box_syscall_mark_intercepted(int syscall_number);
bool box_syscall_is_intercepted(int syscall_number);

bool box_syscall_register_svc_observer(int syscall_number, box_syscall_svc_observer_t observer);

void box_syscall_dispatch_svc_observers(int syscall_number, void *site,
                                        DobbyRegisterContext *context);

bool box_syscall_register_library_load_observer(box_syscall_library_load_observer_t observer);

int box_syscall_install_raw_syscall_hook(void);

void box_syscall_preload_init(void);

void box_syscall_install_hooks(void);
int box_syscall_install_mprotect_hook(void);
bool box_syscall_mprotect_hook_installed(void);
void box_syscall_on_mprotect(void *site, DobbyRegisterContext *context);

#ifdef __cplusplus
}
#endif

#endif  // BOX_SYSCALL_H
