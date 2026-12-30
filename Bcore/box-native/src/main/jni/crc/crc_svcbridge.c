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
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <dobby.h>

#include "io/io.h"
#include "log.h"
#include "syscall/BinarySyscallFinder.h"
#include "syscall/syscall.h"

#ifndef __NR_openat2
#define __NR_openat2 437
#endif
#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
#ifndef __NR_statx
#define __NR_statx 291
#endif
#ifndef __NR_pkey_mprotect
#define __NR_pkey_mprotect 288
#endif
#ifndef __NR_getdents64
#define __NR_getdents64 61
#endif
#ifndef __NR_faccessat2
#define __NR_faccessat2 439
#endif

long crc_syscall_gate(void);
long crc_syscall_gate_impl(long, long, long, long, long, long, long);

#define BOX_CRC_STUB_WORD0 0xAA0603E8u
#define BOX_CRC_STUB_WORD1 0xD4000001u
#define BOX_CRC_STUB_WORD2 0xD65F03C0u

#define BOX_CRC_TRAMPOLINE_LDR 0x58000050u
#define BOX_CRC_TRAMPOLINE_BR 0xD61F0200u

#define BOX_CRC_PAGE_BYTES 4096u
#define BOX_CRC_MAX_PAGES_PER_SWEEP 4096
#define BOX_CRC_MAX_SWEEP_BYTES (256u * 1024u)
#define BOX_CRC_BATCH_PAGES 4u
#define BOX_CRC_BATCH_BYTES (BOX_CRC_PAGE_BYTES * BOX_CRC_BATCH_PAGES)
#define BOX_CRC_MAX_PATCHED_SITES 256

static _Atomic bool g_installed;

static long raw_syscall6(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    register long x4 __asm__("x4") = a4;
    register long x5 __asm__("x5") = a5;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory", "cc");
    return x0;
}

static bool read_user_string(uintptr_t address, char *out, size_t capacity) {
    if (address == 0 || out == NULL || capacity < 2) {
        return false;
    }
    size_t copied = box_syscall_read_self_memory(address, out, capacity - 1);
    if (copied == 0 || copied >= capacity || memchr(out, '\0', copied) == NULL) {
        return false;
    }
    out[copied] = '\0';
    return true;
}

static bool read_user_u64(uintptr_t address, uint64_t *out) {
    if (address == 0 || out == NULL) {
        return false;
    }
    return box_syscall_read_self_memory(address, out, sizeof(*out)) == sizeof(*out);
}

static bool user_path_is_empty(uintptr_t address) {
    if (address == 0) {
        return true;
    }
    char first = 0;
    if (box_syscall_read_self_memory(address, &first, 1) != 1) {
        return false;
    }
    return first == '\0';
}

static _Thread_local char g_user_path[PATH_MAX];

static size_t resolve_fd_module(int fd) {
    if (fd < 0) {
        return SIZE_MAX;
    }
    char link[64];
    const int written = snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (written <= 0 || (size_t)written >= sizeof(link)) {
        return SIZE_MAX;
    }
    char target[PATH_MAX];
    const long count = raw_syscall6(__NR_readlinkat, AT_FDCWD, (long)(intptr_t)link,
                                    (long)(intptr_t)target, (long)(sizeof(target) - 1), 0, 0);
    if (count <= 0) {
        return SIZE_MAX;
    }
    target[count] = '\0';
    return box_crc_module_index_for_image_path(target);
}

static const char *register_module_path(size_t module) {
    static _Thread_local char path[PATH_MAX];
    if (!box_crc_copy_image_module_path(module, path, sizeof(path))) {
        return NULL;
    }
    return path;
}

static int self_proc_fd_number(const char *path) {
    if (path == NULL || strncmp(path, "/proc/", 6) != 0) {
        return -1;
    }
    const char *cursor = path + 6;
    if (strncmp(cursor, "self/fd/", 8) == 0) {
        cursor += 8;
    } else if (strncmp(cursor, "thread-self/fd/", 15) == 0) {
        cursor += 15;
    } else {
        const char *digits = cursor;
        while (*cursor >= '0' && *cursor <= '9') {
            ++cursor;
        }
        if (cursor == digits || strncmp(cursor, "/fd/", 4) != 0) {
            return -1;
        }
        cursor += 4;
    }
    int fd = 0;
    const char *digits = cursor;
    while (*cursor >= '0' && *cursor <= '9') {
        if (fd > 1000000) {
            return -1;
        }
        fd = fd * 10 + (int)(*cursor - '0');
        ++cursor;
    }
    return cursor != digits && *cursor == '\0' ? fd : -1;
}

static const char *real_module_path_for_image_path(const char *path) {
    if (path == NULL || path[0] != '/' || strstr(path, ".art_cache_") == NULL) {
        return NULL;
    }
    const char *real = box_crc_image_view_path(path);
    return real != NULL && real[0] == '/' ? real : NULL;
}

static const char *real_module_path_for_fd_link(const char *path) {
    const int fd = self_proc_fd_number(path);
    if (fd < 0) {
        return NULL;
    }
    const size_t module = resolve_fd_module(fd);
    if (module == SIZE_MAX) {
        return NULL;
    }
    return register_module_path(module);
}

static pthread_mutex_t g_stub_mutex = PTHREAD_MUTEX_INITIALIZER;

static bool patch_stub_page_locked(uintptr_t address, size_t length) {
    if (address == 0 || (address & (BOX_CRC_PAGE_BYTES - 1)) != 0 || length < 16) {
        return false;
    }
    uint32_t words[3];
    memset(words, 0, sizeof(words));
    if (box_syscall_read_self_memory(address, words, sizeof(words)) != sizeof(words)) {
        return false;
    }
    if (words[0] != BOX_CRC_STUB_WORD0 || words[1] != BOX_CRC_STUB_WORD1 ||
        words[2] != BOX_CRC_STUB_WORD2) {
        return false;
    }

    if (raw_syscall6(__NR_mprotect, (long)address, (long)BOX_CRC_PAGE_BYTES,
                     PROT_READ | PROT_WRITE, 0, 0, 0) != 0) {
        return false;
    }

    const uint64_t gate = (uint64_t)(uintptr_t)&crc_syscall_gate;
    uint32_t patch[4];
    patch[0] = BOX_CRC_TRAMPOLINE_LDR;
    patch[1] = BOX_CRC_TRAMPOLINE_BR;
    patch[2] = (uint32_t)(gate & 0xFFFFFFFFu);
    patch[3] = (uint32_t)((gate >> 32) & 0xFFFFFFFFu);

    memcpy((void *)(uintptr_t)address, patch, sizeof(patch));
    __builtin___clear_cache((char *)(uintptr_t)address,
                           (char *)(uintptr_t)address + sizeof(patch));

    if (raw_syscall6(__NR_mprotect, (long)address, (long)BOX_CRC_PAGE_BYTES,
                     PROT_READ | PROT_EXEC, 0, 0, 0) != 0) {
        LOGW("crc: unable to restore RX on stub page at %p", (void *)address);
    }
    LOGI("crc: anonymous syscall stub at %p redirected to gate", (void *)address);
    return true;
}

static bool patch_stub_page(uintptr_t address, size_t length) {
    pthread_mutex_lock(&g_stub_mutex);
    bool patched = patch_stub_page_locked(address, length);
    pthread_mutex_unlock(&g_stub_mutex);
    return patched;
}

typedef struct box_crc_sweep_context {
    uint8_t *window;
    size_t page;
    int inspected;
    int patched;
} box_crc_sweep_context_t;

static bool visit_stub_mapping(const box_syscall_maps_entry_t *entry, void *context) {
    box_crc_sweep_context_t *sweep = (box_crc_sweep_context_t *)context;
    if (sweep->inspected >= BOX_CRC_MAX_PAGES_PER_SWEEP) {
        return false;
    }
    if (entry->path[0] == '/') {
        return true;
    }
    if (strchr(entry->perm, 'x') == NULL || strchr(entry->perm, 'r') == NULL) {
        return true;
    }
    if (entry->end - entry->start > BOX_CRC_MAX_SWEEP_BYTES) {
        return true;
    }

    const uintptr_t page = sweep->page;
    uintptr_t address = (entry->start + page - 1) & ~(page - 1);
    while (address < entry->end) {
        if (sweep->inspected >= BOX_CRC_MAX_PAGES_PER_SWEEP) {
            return false;
        }
        size_t window_bytes = (size_t)(entry->end - address);
        if (window_bytes > BOX_CRC_BATCH_BYTES) {
            window_bytes = BOX_CRC_BATCH_BYTES;
        }
        const size_t copied = box_syscall_read_self_memory(address, sweep->window, window_bytes);
        if (copied == 0) {
            address += window_bytes;
            sweep->inspected += (int)(window_bytes / page);
            continue;
        }
        for (size_t offset = 0; offset + 12 <= copied; offset += page) {
            if (sweep->inspected >= BOX_CRC_MAX_PAGES_PER_SWEEP) {
                return false;
            }
            ++sweep->inspected;
            uint32_t words[3];
            memcpy(words, sweep->window + offset, sizeof(words));
            if (words[0] != BOX_CRC_STUB_WORD0 || words[1] != BOX_CRC_STUB_WORD1 ||
                words[2] != BOX_CRC_STUB_WORD2) {
                continue;
            }
            if (patch_stub_page(address + offset, (size_t)(entry->end - (address + offset)))) {
                ++sweep->patched;
            }
        }
        address += window_bytes;
    }
    return true;
}

static int sweep_anonymous_stubs(void) {
    uint8_t window[BOX_CRC_BATCH_BYTES];
    box_crc_sweep_context_t sweep;
    sweep.window = window;
    sweep.page = BOX_CRC_PAGE_BYTES;
    sweep.inspected = 0;
    sweep.patched = 0;
    box_syscall_for_each_maps_entry(visit_stub_mapping, &sweep);
    return sweep.patched;
}

static void handle_exec_grant(DobbyRegisterContext *context) {
    const int prot = (int)context->general.regs.x2;
    if ((prot & PROT_EXEC) == 0 || (prot & PROT_WRITE) != 0) {
        return;
    }
    patch_stub_page((uintptr_t)context->general.regs.x0, (size_t)context->general.regs.x1);
}

static _Atomic uintptr_t g_patched_sites[BOX_CRC_MAX_PATCHED_SITES];
static _Atomic int g_patched_site_count;

static bool site_already_patched(uintptr_t site) {
    int count = atomic_load_explicit(&g_patched_site_count, memory_order_acquire);
    if (count > BOX_CRC_MAX_PATCHED_SITES) {
        count = BOX_CRC_MAX_PATCHED_SITES;
    }
    for (int i = count - 1; i >= 0; --i) {
        if (atomic_load_explicit(&g_patched_sites[i], memory_order_relaxed) == site) {
            return true;
        }
    }
    return false;
}

static void remember_patched_site(uintptr_t site) {
    const int index = atomic_load_explicit(&g_patched_site_count, memory_order_relaxed);
    if (index >= BOX_CRC_MAX_PATCHED_SITES) {
        return;
    }
    atomic_store_explicit(&g_patched_sites[index], site, memory_order_relaxed);
    atomic_store_explicit(&g_patched_site_count, index + 1, memory_order_release);
}

static void on_probe_svc_site(void *site, DobbyRegisterContext *context) {
    if (context == NULL) {
        return;
    }
    const int number = (int)context->general.regs.x8;
    if (!box_syscall_is_intercepted(number)) {
        return;
    }
    if (number == (int)__NR_mprotect) {
        box_syscall_on_mprotect(site, context);
    }
    box_syscall_dispatch_svc_observers(number, site, context);
}

static int g_sites_instrumented = 0;
static pthread_mutex_t g_instrument_mutex = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;

typedef struct box_crc_path_list {
    char **items;
    size_t count;
    size_t capacity;
} box_crc_path_list_t;

#define BOX_CRC_PATH_LIST_INIT {NULL, 0, 0}

static bool path_list_push(box_crc_path_list_t *list, const char *text) {
    if (list == NULL || text == NULL) {
        return false;
    }
    if (list->count == list->capacity) {
        size_t capacity = list->capacity != 0 ? list->capacity * 2 : 8;
        if (capacity > SIZE_MAX / sizeof(char *)) {
            return false;
        }
        char **items = (char **)realloc(list->items, capacity * sizeof(char *));
        if (items == NULL) {
            return false;
        }
        list->items = items;
        list->capacity = capacity;
    }
    char *copy = strdup(text);
    if (copy == NULL) {
        return false;
    }
    list->items[list->count] = copy;
    ++list->count;
    return true;
}

static bool path_list_contains(const box_crc_path_list_t *list, const char *text) {
    if (list == NULL || text == NULL) {
        return false;
    }
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i], text) == 0) {
            return true;
        }
    }
    return false;
}

static void path_list_free(box_crc_path_list_t *list) {
    if (list == NULL) {
        return;
    }
    for (size_t i = 0; i < list->count; ++i) {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static void path_list_copy(box_crc_path_list_t *dst, const box_crc_path_list_t *src) {
    if (dst == NULL || src == NULL) {
        return;
    }
    for (size_t i = 0; i < src->count; ++i) {
        if (!path_list_push(dst, src->items[i])) {
            break;
        }
    }
}

static box_crc_path_list_t g_scanned_libraries = BOX_CRC_PATH_LIST_INIT;

static size_t instrumented_library_count(void) {
    pthread_mutex_lock(&g_instrument_mutex);
    const size_t count = g_scanned_libraries.count;
    pthread_mutex_unlock(&g_instrument_mutex);
    return count;
}

static bool collect_svc_site(const char *source, int syscall_number, void *site);

static int instrument_library(const char *path) {
    box_syscall_exec_range_list_t ranges = BOX_SYSCALL_EXEC_RANGE_LIST_INIT;
    if (!box_syscall_collect_loaded_library_ranges(path, &ranges) || ranges.count == 0) {
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }

    pthread_mutex_lock(&g_instrument_mutex);
    if (path_list_contains(&g_scanned_libraries, path)) {
        pthread_mutex_unlock(&g_instrument_mutex);
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }

    size_t module = box_crc_add_image_module(path);
    if (module == SIZE_MAX || !box_crc_image_container_active(module)) {
        LOGD("crc: unable to mirror instrumented library %s", path);
        pthread_mutex_unlock(&g_instrument_mutex);
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }
    if (!path_list_push(&g_scanned_libraries, path)) {
        pthread_mutex_unlock(&g_instrument_mutex);
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }

    g_sites_instrumented = 0;
    box_syscall_scan_exec_ranges(path, &ranges, &collect_svc_site);
    const int sites = g_sites_instrumented;
    pthread_mutex_unlock(&g_instrument_mutex);
    box_syscall_exec_range_list_clear(&ranges);
    return sites;
}

static void on_library_loaded(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return;
    }
    if (box_crc_image_module_count() == 0) {
        return;
    }
    char module[PATH_MAX];
    box_syscall_strip_deleted_suffix(path, module, sizeof(module));
    if (!box_syscall_is_app_so_path(module)) {
        return;
    }

    {
        pthread_mutex_lock(&g_instrument_mutex);
        const bool already = path_list_contains(&g_scanned_libraries, module);
        pthread_mutex_unlock(&g_instrument_mutex);
        if (already) {
            return;
        }
    }

    const int sites = instrument_library(module);
    if (sites > 0) {
        LOGI("crc: instrumented %d syscall site(s) in %s at load time", sites, module);
    }

    const int stubs = sweep_anonymous_stubs();
    if (stubs > 0) {
        LOGI("crc: redirected %d anonymous syscall stub page(s) after loading %s", stubs,
             module);
    }
}

typedef struct box_crc_pending_library_context {
    const box_crc_path_list_t *scanned;
    box_crc_path_list_t *pending;
} box_crc_pending_library_context_t;

static bool visit_candidate_library(const box_syscall_maps_entry_t *entry, void *context) {
    box_crc_pending_library_context_t *visit =
            (box_crc_pending_library_context_t *)context;
    if (entry->path[0] != '/') {
        return true;
    }
    if (!box_syscall_is_app_so_path(entry->path)) {
        return true;
    }
    char path[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, path, sizeof(path));
    if (path_list_contains(visit->scanned, path) || path_list_contains(visit->pending, path)) {
        return true;
    }
    path_list_push(visit->pending, path);
    return true;
}

static int instrument_probe_modules(void) {
    if (box_crc_image_module_count() == 0) {
        return 0;
    }

    box_crc_path_list_t scanned = BOX_CRC_PATH_LIST_INIT;
    {
        pthread_mutex_lock(&g_instrument_mutex);
        path_list_copy(&scanned, &g_scanned_libraries);
        pthread_mutex_unlock(&g_instrument_mutex);
    }

    box_crc_path_list_t pending = BOX_CRC_PATH_LIST_INIT;
    box_crc_pending_library_context_t visit;
    visit.scanned = &scanned;
    visit.pending = &pending;
    box_syscall_for_each_maps_entry(visit_candidate_library, &visit);

    int instrumented = 0;
    for (size_t i = 0; i < pending.count; ++i) {
        instrumented += instrument_library(pending.items[i]);
    }
    path_list_free(&pending);
    path_list_free(&scanned);
    return instrumented;
}

static void *stub_watchdog_main(void *arg) {
    (void)arg;
    int since_sweep = 0;
    for (int round = 0;; ++round) {
        if (box_crc_image_module_count() != 0) {
            const int probe_interval = round < 120 ? 2 : (round < 400 ? 10 : 50);
            if (round % probe_interval == 0) {
                const size_t libraries_before = instrumented_library_count();
                const int sites = instrument_probe_modules();
                if (sites > 0) {
                    LOGI("crc: watchdog instrumented %d application so syscall site(s)", sites);
                }
                if (instrumented_library_count() != libraries_before) {
                    since_sweep = 0;
                    const int stubs = sweep_anonymous_stubs();
                    if (stubs > 0) {
                        LOGI("crc: watchdog redirected %d anonymous syscall stub page(s)", stubs);
                    }
                }
            }

            ++since_sweep;
            const int sweep_interval = round < 120 ? 5 : (round < 400 ? 20 : 100);
            if (since_sweep >= sweep_interval) {
                since_sweep = 0;
                const int stubs = sweep_anonymous_stubs();
                if (stubs > 0) {
                    LOGI("crc: watchdog redirected %d anonymous syscall stub page(s)", stubs);
                }
            }
        }

        struct timespec delay;
        memset(&delay, 0, sizeof(delay));
        if (round < 40) {
            delay.tv_nsec = 10000000L;
        } else if (round < 120) {
            delay.tv_nsec = 25000000L;
        } else if (round < 300) {
            delay.tv_nsec = 100000000L;
        } else if (round < 600) {
            delay.tv_nsec = 250000000L;
        } else if (round < 1200) {
            delay.tv_nsec = 500000000L;
        } else if (round < 2400) {
            delay.tv_sec = 1;
        } else {
            delay.tv_sec = 2;
        }
        raw_syscall6(__NR_nanosleep, (long)(intptr_t)&delay, 0, 0, 0, 0, 0);
    }
    return NULL;
}

static void on_svc_mprotect(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_mprotect) {
        return;
    }
    handle_exec_grant(context);
}

static const char *redirect_path(int dirfd, const char *path, int flags) {
    const size_t module = box_crc_find_redirect_module(dirfd, path, flags);
    if (module == SIZE_MAX) {
        return NULL;
    }
    return box_crc_refresh_image_file(module);
}

static void on_svc_openat2(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_openat2) {
        return;
    }

    const int dirfd = (int)context->general.regs.x0;
    const uintptr_t path_address = (uintptr_t)context->general.regs.x1;
    const uintptr_t how_address = (uintptr_t)context->general.regs.x2;
    uint64_t flags = 0;
    if (!read_user_u64(how_address, &flags) ||
        !read_user_string(path_address, g_user_path, sizeof(g_user_path))) {
        return;
    }

    const char *image = redirect_path(dirfd, g_user_path, (int)flags);
    if (image == NULL) {
        return;
    }
    context->general.regs.x1 = (uint64_t)(uintptr_t)image;
}

static void on_svc_newfstatat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_newfstatat) {
        return;
    }
    const int flags = (int)context->general.regs.x3;
    if ((flags & AT_EMPTY_PATH) == 0 ||
        !user_path_is_empty((uintptr_t)context->general.regs.x1)) {
        if (!read_user_string((uintptr_t)context->general.regs.x1, g_user_path,
                              sizeof(g_user_path))) {
            return;
        }
        const char *real = real_module_path_for_image_path(g_user_path);
        if (real == NULL) {
            real = real_module_path_for_fd_link(g_user_path);
        }
        if (real != NULL) {
            context->general.regs.x0 = (uint64_t)AT_FDCWD;
            context->general.regs.x1 = (uint64_t)(uintptr_t)real;
        }
        return;
    }

    const size_t module = resolve_fd_module((int)context->general.regs.x0);
    if (module == SIZE_MAX) {
        return;
    }
    const char *real = register_module_path(module);
    if (real == NULL) {
        return;
    }

    context->general.regs.x1 = (uint64_t)(uintptr_t)real;
    context->general.regs.x3 = 0;
}

static void on_svc_fstat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_fstat) {
        return;
    }

    const size_t module = resolve_fd_module((int)context->general.regs.x0);
    if (module == SIZE_MAX) {
        return;
    }
    const char *real = register_module_path(module);
    if (real == NULL) {
        return;
    }

    const uint64_t stat_buffer = context->general.regs.x1;
    context->general.regs.x8 = (uint64_t)__NR_newfstatat;
    context->general.regs.x0 = (uint64_t)AT_FDCWD;
    context->general.regs.x1 = (uint64_t)(uintptr_t)real;
    context->general.regs.x2 = stat_buffer;
    context->general.regs.x3 = 0;
}

static void on_svc_statx(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_statx) {
        return;
    }
    if (((int)context->general.regs.x2 & AT_EMPTY_PATH) == 0 ||
        !user_path_is_empty((uintptr_t)context->general.regs.x1)) {
        if (!read_user_string((uintptr_t)context->general.regs.x1, g_user_path,
                              sizeof(g_user_path))) {
            return;
        }
        const char *real = real_module_path_for_image_path(g_user_path);
        if (real == NULL) {
            real = real_module_path_for_fd_link(g_user_path);
        }
        if (real != NULL) {
            context->general.regs.x0 = (uint64_t)AT_FDCWD;
            context->general.regs.x1 = (uint64_t)(uintptr_t)real;
            context->general.regs.x2 = 0;
        }
        return;
    }

    const size_t module = resolve_fd_module((int)context->general.regs.x0);
    if (module == SIZE_MAX) {
        return;
    }
    const char *real = register_module_path(module);
    if (real == NULL) {
        return;
    }

    context->general.regs.x0 = (uint64_t)AT_FDCWD;
    context->general.regs.x1 = (uint64_t)(uintptr_t)real;
    context->general.regs.x2 = 0;
}

static void on_svc_pkey_mprotect(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_pkey_mprotect) {
        return;
    }
    handle_exec_grant(context);
}

#ifdef __NR_open
static void on_svc_open(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL || (int)context->general.regs.x8 != (int)__NR_open) {
        return;
    }
    if (!read_user_string((uintptr_t)context->general.regs.x0, g_user_path,
                          sizeof(g_user_path))) {
        return;
    }
    const char *image = redirect_path(AT_FDCWD, g_user_path,
                                      (int)context->general.regs.x1);
    if (image != NULL) {
        context->general.regs.x0 = (uint64_t)(uintptr_t)image;
    }
}
#endif

static void on_svc_readlinkat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL || (int)context->general.regs.x8 != (int)__NR_readlinkat) {
        return;
    }
    if (!read_user_string((uintptr_t)context->general.regs.x1, g_user_path,
                          sizeof(g_user_path))) {
        return;
    }
    const int fd = self_proc_fd_number(g_user_path);
    if (fd < 0) {
        return;
    }
    const size_t module = resolve_fd_module(fd);
    if (module == SIZE_MAX) {
        return;
    }
    const char *real = register_module_path(module);
    if (real == NULL) {
        return;
    }
    context->general.regs.x0 = (uint64_t)AT_FDCWD;
    context->general.regs.x1 = (uint64_t)(uintptr_t)real;
}

static void on_svc_faccessat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    const int number = (int)context->general.regs.x8;
    if (number != (int)__NR_faccessat && number != (int)__NR_faccessat2) {
        return;
    }
    if (!read_user_string((uintptr_t)context->general.regs.x1, g_user_path,
                          sizeof(g_user_path))) {
        return;
    }
    const char *real = real_module_path_for_image_path(g_user_path);
    if (real == NULL) {
        real = real_module_path_for_fd_link(g_user_path);
    }
    if (real == NULL) {
        return;
    }
    context->general.regs.x0 = (uint64_t)AT_FDCWD;
    context->general.regs.x1 = (uint64_t)(uintptr_t)real;
}

typedef struct box_crc_svc_observer_spec {
    const char *name;
    int number;
    box_syscall_svc_observer_t observer;
} box_crc_svc_observer_spec_t;

static const box_crc_svc_observer_spec_t g_svc_observers[] = {
        {"mprotect", __NR_mprotect, &on_svc_mprotect},
        {"openat2", __NR_openat2, &on_svc_openat2},
        {"newfstatat", __NR_newfstatat, &on_svc_newfstatat},
        {"fstat", __NR_fstat, &on_svc_fstat},
        {"statx", __NR_statx, &on_svc_statx},
        {"pkey_mprotect", __NR_pkey_mprotect, &on_svc_pkey_mprotect},
        {"readlinkat", __NR_readlinkat, &on_svc_readlinkat},
        {"faccessat", __NR_faccessat, &on_svc_faccessat},
        {"faccessat2", __NR_faccessat2, &on_svc_faccessat},
#ifdef __NR_open
        {"open", __NR_open, &on_svc_open},
#endif
};

#define BOX_CRC_SVC_OBSERVER_COUNT (sizeof(g_svc_observers) / sizeof(g_svc_observers[0]))

static bool is_bridge_syscall(int syscall_number) {
    if (syscall_number == (int)__NR_mprotect ||
        syscall_number == (int)__NR_pkey_mprotect ||
        syscall_number == (int)__NR_openat ||
        syscall_number == (int)__NR_openat2 ||
        syscall_number == (int)__NR_newfstatat ||
        syscall_number == (int)__NR_fstat ||
        syscall_number == (int)__NR_statx ||
        syscall_number == (int)__NR_readlinkat ||
        syscall_number == (int)__NR_faccessat ||
        syscall_number == (int)__NR_faccessat2) {
        return true;
    }
#ifdef __NR_open
    return syscall_number == (int)__NR_open;
#else
    return false;
#endif
}

static bool collect_svc_site(const char *source, int syscall_number, void *site) {
    (void)source;
    if (site == NULL) {
        return true;
    }
    if (syscall_number >= 0 && !is_bridge_syscall(syscall_number)) {
        return true;
    }

    const uintptr_t address = (uintptr_t)site;
    if ((address & 3u) != 0 || site_already_patched(address)) {
        return true;
    }

    box_syscall_memory_range_state_t window;
    if (!box_syscall_query_memory_range(address, 16, &window) || !window.fully_mapped ||
        !window.all_executable || !window.all_readable) {
        return true;
    }
    uint32_t head[4];
    memset(head, 0, sizeof(head));
    if (box_syscall_read_self_memory(address, head, sizeof(head)) != sizeof(head)) {
        return true;
    }
    if (box_syscall_has_terminator_in_head(head)) {
        return true;
    }
    if (!box_syscall_prepare_code_page_for_patch(address)) {
        return true;
    }
    box_syscall_code_page_protection_t pages[2];
    memset(pages, 0, sizeof(pages));
    const size_t page_count = box_syscall_capture_code_pages(address, 16, pages, 2);

    int result = RT_FAILED;
    {
        box_syscall_patch_guard_t guard;
        box_syscall_patch_guard_enter(&guard);
        result = DobbyInstrument(site, on_probe_svc_site);
        box_syscall_patch_guard_leave(&guard);
    }
    if (page_count != 0) {
        box_syscall_restore_code_pages(pages, page_count);
    }
    remember_patched_site(address);
    if (result == RT_SUCCESS) {
        ++g_sites_instrumented;
    }
    return true;
}

__asm__(
    ".text\n"
    ".balign 4\n"
    ".global crc_syscall_gate\n"
    ".type crc_syscall_gate, %function\n"
    "crc_syscall_gate:\n"
    "stp x29, x30, [sp, #-16]!\n"
    "mov x29, sp\n"
    "sub sp, sp, #16\n"
    "str x6, [sp]\n"
    "bl crc_syscall_gate_impl\n"
    "add sp, sp, #16\n"
    "ldp x29, x30, [sp], #16\n"
    "ret\n"
    ".size crc_syscall_gate, . - crc_syscall_gate\n");

long crc_syscall_gate_impl(long a0, long a1, long a2, long a3, long a4, long a5, long nr) {
    if (nr == __NR_openat2) {
        const uintptr_t path_address = (uintptr_t)a1;
        const uintptr_t how_address = (uintptr_t)a2;
        uint64_t flags = 0;
        if (read_user_u64(how_address, &flags) &&
            read_user_string(path_address, g_user_path, sizeof(g_user_path))) {
            const char *image = redirect_path((int)a0, g_user_path, (int)flags);
            if (image != NULL) {
                return raw_syscall6(nr, a0, (long)(intptr_t)image, a2, a3, a4, a5);
            }
        }
    } else if (nr == __NR_openat) {
        if (read_user_string((uintptr_t)a1, g_user_path, sizeof(g_user_path))) {
            const char *image = redirect_path((int)a0, g_user_path, (int)a2);
            if (image != NULL) {
                return raw_syscall6(nr, a0, (long)(intptr_t)image, a2, a3, a4, a5);
            }
        }
#ifdef __NR_open
    } else if (nr == __NR_open) {
        if (read_user_string((uintptr_t)a0, g_user_path, sizeof(g_user_path))) {
            const char *image = redirect_path(AT_FDCWD, g_user_path, (int)a1);
            if (image != NULL) {
                return raw_syscall6(nr, (long)(intptr_t)image, a1, a2, a3, a4, a5);
            }
        }
#endif
    } else if (nr == __NR_newfstatat) {
        if (((int)a3 & AT_EMPTY_PATH) != 0 && user_path_is_empty((uintptr_t)a1)) {
            const size_t module = resolve_fd_module((int)a0);
            if (module != SIZE_MAX) {
                const char *real = register_module_path(module);
                if (real != NULL) {
                    return raw_syscall6(__NR_newfstatat, AT_FDCWD, (long)(intptr_t)real, a2, a3,
                                        a4, a5);
                }
            }
        } else if (read_user_string((uintptr_t)a1, g_user_path, sizeof(g_user_path))) {
            const char *real = real_module_path_for_image_path(g_user_path);
            if (real == NULL) {
                real = real_module_path_for_fd_link(g_user_path);
            }
            if (real != NULL) {
                return raw_syscall6(nr, AT_FDCWD, (long)(intptr_t)real, a2, a3, a4, a5);
            }
        }
    } else if (nr == __NR_readlinkat) {
        if (read_user_string((uintptr_t)a1, g_user_path, sizeof(g_user_path))) {
            const int fd = self_proc_fd_number(g_user_path);
            if (fd >= 0) {
                const size_t module = resolve_fd_module(fd);
                if (module != SIZE_MAX) {
                    const char *real = register_module_path(module);
                    if (real != NULL) {
                        return raw_syscall6(nr, AT_FDCWD, (long)(intptr_t)real, a2, a3, a4, a5);
                    }
                }
            }
        }
    } else if (nr == __NR_faccessat || nr == __NR_faccessat2) {
        if (read_user_string((uintptr_t)a1, g_user_path, sizeof(g_user_path))) {
            const char *real = real_module_path_for_image_path(g_user_path);
            if (real == NULL) {
                real = real_module_path_for_fd_link(g_user_path);
            }
            if (real != NULL) {
                return raw_syscall6(nr, AT_FDCWD, (long)(intptr_t)real, a2, a3, a4, a5);
            }
        }
    } else if (nr == __NR_fstat) {
        const size_t module = resolve_fd_module((int)a0);
        if (module != SIZE_MAX) {
            const char *real = register_module_path(module);
            if (real != NULL) {
                return raw_syscall6(__NR_newfstatat, AT_FDCWD, (long)(intptr_t)real, a1, 0, 0,
                                    0);
            }
        }
    } else if (nr == __NR_statx) {
        if (((int)a2 & AT_EMPTY_PATH) != 0 && user_path_is_empty((uintptr_t)a1)) {
            const size_t module = resolve_fd_module((int)a0);
            if (module != SIZE_MAX) {
                const char *real = register_module_path(module);
                if (real != NULL) {
                    return raw_syscall6(nr, AT_FDCWD, (long)(intptr_t)real, 0, a3, a4, a5);
                }
            }
        } else if (read_user_string((uintptr_t)a1, g_user_path, sizeof(g_user_path))) {
            const char *real = real_module_path_for_image_path(g_user_path);
            if (real == NULL) {
                real = real_module_path_for_fd_link(g_user_path);
            }
            if (real != NULL) {
                return raw_syscall6(nr, AT_FDCWD, (long)(intptr_t)real, 0, a3, a4, a5);
            }
        }
    } else if (nr == __NR_getdents64) {
        if (a1 == 0) {
            return raw_syscall6(nr, a0, a1, a2, a3, a4, a5);
        }
        for (int attempt = 0; attempt <= BOX_IO_DIRENT_FILTER_RETRIES; ++attempt) {
            const long result = raw_syscall6(nr, a0, a1, a2, a3, a4, a5);
            if (result <= 0) {
                return result;
            }
            const size_t kept = box_io_filter_dirent_buffer((void *)(uintptr_t)a1,
                                                            (size_t)result);
            if (kept != 0) {
                return (long)kept;
            }
        }
        return 0;
    }

    return raw_syscall6(nr, a0, a1, a2, a3, a4, a5);
}

bool box_crc_install_svc_bridge(void) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return true;
    }

    size_t registered = 0;
    for (size_t i = 0; i < BOX_CRC_SVC_OBSERVER_COUNT; ++i) {
        if (box_syscall_register_svc_observer(g_svc_observers[i].number,
                                             g_svc_observers[i].observer)) {
            ++registered;
        } else {
            LOGW("crc: unable to register the %s syscall observer", g_svc_observers[i].name);
        }
    }

    const bool any = registered != 0;
    if (!any) {
        LOGW("crc: register svc observers failed");
    }

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("crc: svc bridge %s (%zu of %zu observers)", any ? "installed" : "unavailable",
         registered, BOX_CRC_SVC_OBSERVER_COUNT);

    if (!box_syscall_register_library_load_observer(&on_library_loaded)) {
        LOGW("crc: unable to register the library load observer");
    }

    const int initial_sites = instrument_probe_modules();
    if (initial_sites > 0) {
        LOGI("crc: instrumented %d syscall site(s) in already loaded libraries", initial_sites);
    }

    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&thread, &attr, &stub_watchdog_main, NULL) != 0) {
        LOGW("crc: unable to start the anonymous stub watchdog");
    } else {
        LOGI("crc: anonymous stub watchdog started");
    }
    pthread_attr_destroy(&attr);
    return any;
}

bool box_crc_svc_bridge_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}
