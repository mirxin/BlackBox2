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

#include "hide/hide.h"

#include <limits.h>
#include <link.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include "common/util.h"
#include "common/xdl-bridge.h"
#include "config/config.h"
#include "hook/hook.h"
#include "log.h"

typedef int (*box_hide_iterate_fn_t)(int (*)(struct dl_phdr_info *, size_t, void *), void *);

static box_hook_slot_t g_original = BOX_HOOK_SLOT_INIT;
static _Atomic bool g_installed = false;
static pthread_mutex_t g_install_mutex = PTHREAD_MUTEX_INITIALIZER;

static _Atomic(box_hide_extra_disguise_matcher_t) g_extra_matcher = NULL;

static char g_own_directory[PATH_MAX];
static size_t g_own_directory_length = 0;

#define BOX_HIDE_PHDR_MAX_FRAMEWORK_RANGES 32
static uintptr_t g_framework_low[BOX_HIDE_PHDR_MAX_FRAMEWORK_RANGES];
static uintptr_t g_framework_high[BOX_HIDE_PHDR_MAX_FRAMEWORK_RANGES];
static size_t g_framework_range_count = 0;

static bool needs_disguise(const char *path);

static bool own_directory_is_empty(void) {
    return g_own_directory_length == 0;
}

static bool resolve_module_range(uintptr_t load_bias, const void *phdr, size_t phnum,
                                 uintptr_t *low_out, uintptr_t *high_out) {
    if (phdr == NULL || phnum == 0) {
        return false;
    }
    const ElfW(Phdr) *headers = (const ElfW(Phdr) *)phdr;
    uintptr_t low = UINTPTR_MAX;
    uintptr_t high = 0;
    for (size_t i = 0; i < phnum; ++i) {
        const ElfW(Phdr) *ph = &headers[i];
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) {
            continue;
        }
        if ((uint64_t)ph->p_vaddr > UINTPTR_MAX - load_bias) {
            continue;
        }
        const uintptr_t begin = load_bias + (uintptr_t)ph->p_vaddr;
        if ((uint64_t)ph->p_memsz > UINTPTR_MAX - begin) {
            continue;
        }
        const uintptr_t end = begin + (uintptr_t)ph->p_memsz;
        if (begin < low) {
            low = begin;
        }
        if (end > high) {
            high = end;
        }
    }
    if (low == UINTPTR_MAX || high <= low) {
        return false;
    }
    *low_out = low;
    *high_out = high;
    return true;
}

static void add_framework_range(uintptr_t low, uintptr_t high) {
    if (high <= low || g_framework_range_count >= BOX_HIDE_PHDR_MAX_FRAMEWORK_RANGES) {
        return;
    }
    for (size_t i = 0; i < g_framework_range_count; ++i) {
        if (g_framework_low[i] == low && g_framework_high[i] == high) {
            return;
        }
    }
    g_framework_low[g_framework_range_count] = low;
    g_framework_high[g_framework_range_count] = high;
    ++g_framework_range_count;
}

static int collect_framework_range(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    (void)data;
    if (info == NULL || !needs_disguise(info->dlpi_name)) {
        return 0;
    }
    uintptr_t low = 0;
    uintptr_t high = 0;
    if (resolve_module_range((uintptr_t)info->dlpi_addr, info->dlpi_phdr, info->dlpi_phnum,
                             &low, &high)) {
        add_framework_range(low, high);
    }
    return 0;
}

static bool needs_disguise(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }
    if (!own_directory_is_empty() &&
        strncmp(path, g_own_directory, g_own_directory_length) == 0) {
        return true;
    }
    if (box_config_is_owned_directory(path)) {
        return true;
    }
    if (box_hide_classhide_path(path)) {
        return true;
    }
    if (box_config_is_self_library(box_util_base_name(path))) {
        return true;
    }

    box_hide_extra_disguise_matcher_t extra =
            atomic_load_explicit(&g_extra_matcher, memory_order_acquire);
    return extra != NULL && extra(path);
}

static const char *disguised_name(const char *path, char *buffer, size_t size) {
    snprintf(buffer, size, "/apex/com.android.runtime/lib64/%s", box_util_base_name(path));
    return buffer;
}

static bool callback_is_framework(const void *callback) {
    if (g_framework_range_count == 0) {
        return true;
    }
    const uintptr_t address = (uintptr_t)callback;
    for (size_t i = 0; i < g_framework_range_count; ++i) {
        if (address >= g_framework_low[i] && address < g_framework_high[i]) {
            return true;
        }
    }
    return false;
}

static bool read_word(uintptr_t address, uint32_t *out) {
    struct iovec local;
    struct iovec remote;
    local.iov_base = out;
    local.iov_len = sizeof(*out);
    remote.iov_base = (void *)address;
    remote.iov_len = sizeof(*out);
    const long copied =
            syscall(__NR_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    return copied == (long)sizeof(*out);
}

static void *decode_branch_target(void *function) {
    if (function == NULL) {
        return NULL;
    }
    uint32_t word = 0;
    if (!read_word((uintptr_t)function, &word)) {
        return NULL;
    }
    if ((word & 0xFC000000u) != 0x14000000u) {
        return NULL;
    }
    const int32_t imm = (int32_t)(word << 6) >> 6;
    return (uint8_t *)function + (ptrdiff_t)imm * 4;
}

typedef struct box_hide_bridge {
    int (*callback)(struct dl_phdr_info *, size_t, void *);
    void *data;
} box_hide_bridge_t;

static int filtered_callback(struct dl_phdr_info *info, size_t size, void *data) {
    box_hide_bridge_t *bridge = (box_hide_bridge_t *)data;
    if (info == NULL || !needs_disguise(info->dlpi_name)) {
        return bridge->callback(info, size, bridge->data);
    }

    if (size < offsetof(struct dl_phdr_info, dlpi_name) + sizeof(info->dlpi_name)) {
        return bridge->callback(info, size, bridge->data);
    }

    struct dl_phdr_info copy;
    const size_t copy_size = size < sizeof(copy) ? size : sizeof(copy);
    memcpy(&copy, info, copy_size);
    char name[PATH_MAX];
    copy.dlpi_name = disguised_name(info->dlpi_name, name, sizeof(name));
    return bridge->callback(&copy, copy_size, bridge->data);
}

static int hooked_iterate(int (*callback)(struct dl_phdr_info *, size_t, void *), void *data) {
    box_hide_iterate_fn_t original = (box_hide_iterate_fn_t)box_hook_slot_get(&g_original);
    if (original == NULL) {
        return 0;
    }
    if (callback == NULL || callback_is_framework((const void *)(void (*)(void))callback)) {
        return original(callback, data);
    }

    box_hide_bridge_t bridge;
    bridge.callback = callback;
    bridge.data = data;
    return original(&filtered_callback, &bridge);
}

int box_hide_install_phdr_hider(const char *own_directory) {
    pthread_mutex_lock(&g_install_mutex);
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        pthread_mutex_unlock(&g_install_mutex);
        return 0;
    }

    if (own_directory != NULL && own_directory[0] == '/') {
        const size_t length = strnlen(own_directory, sizeof(g_own_directory) - 1);
        memcpy(g_own_directory, own_directory, length);
        g_own_directory[length] = '\0';
        g_own_directory_length = length;
    }

    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (box_xdl_address_info((void *)(void (*)(void))&box_hide_install_phdr_hider, &info)) {
        uintptr_t low = 0;
        uintptr_t high = 0;
        if (resolve_module_range((uintptr_t)info.dli_fbase, info.dlpi_phdr, info.dlpi_phnum,
                                 &low, &high)) {
            add_framework_range(low, high);
        }
    }
    box_xdl_iterate(collect_framework_range, NULL, XDL_FULL_PATHNAME);

    bool hooked = false;

    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (box_hook_installer_valid(&installer)) {
        hooked = box_hook_installer_hook(&installer, "dl_iterate_phdr",
                                         (dobby_dummy_func_t)(void (*)(void))&hooked_iterate,
                                         &g_original, /*force_inline=*/true);
        if (hooked && !box_hook_slot_available(&g_original)) {
            hooked = false;
        }
    }

    if (!hooked) {
        void *target = box_xdl_linker_sym("__loader_dl_iterate_phdr", NULL);
        if (target == NULL) {
            void *libc_entry = box_xdl_system_sym("dl_iterate_phdr", NULL);
            target = decode_branch_target(libc_entry);
            if (target == libc_entry) {
                target = NULL;
            }
        }
        if (target != NULL) {
            box_hook_install_t request;
            memset(&request, 0, sizeof(request));
            request.symbol = "__loader_dl_iterate_phdr";
            request.callee = "ld-android.so";
            request.target = target;
            request.replacement = (dobby_dummy_func_t)(void (*)(void))&hooked_iterate;
            request.publish = &box_hook_publish_to_slot;
            request.context = &g_original;
            request.force_inline = true;
            hooked = box_hook_install_request(&request) &&
                     box_hook_slot_available(&g_original);
        }
    }

    if (!hooked) {
        LOGW("hide: hook dl_iterate_phdr failed; module list stays visible");
        pthread_mutex_unlock(&g_install_mutex);
        return 0;
    }

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("hide: dl_iterate_phdr hider installed (own dir=%s)",
         own_directory_is_empty() ? "<unknown>" : g_own_directory);
    pthread_mutex_unlock(&g_install_mutex);
    return 1;
}

bool box_hide_phdr_hider_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}

void box_hide_set_extra_disguise_matcher(box_hide_extra_disguise_matcher_t matcher) {
    atomic_store_explicit(&g_extra_matcher, matcher, memory_order_release);
}
