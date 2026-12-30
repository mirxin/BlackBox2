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
#include "common/xdl-bridge.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "common/util.h"
#include "log.h"

void *box_xdl_open(const char *lib_name, int flags) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        LOGE("xdl: open called without a library name");
        return NULL;
    }

    void *handle = xdl_open(lib_name, flags);
    if (handle == NULL) {
        LOGW("xdl: unable to open %s", lib_name);
    }
    return handle;
}

void *box_xdl_close(void *handle) {
    if (handle == NULL) {
        return NULL;
    }
    return xdl_close(handle);
}

#define BOX_XDL_SYSTEM_LIBRARY_COUNT 5

static const char *const g_system_libraries[BOX_XDL_SYSTEM_LIBRARY_COUNT] = {
        "libc.so",
        "libdl.so",
        "linker64",
        "linker",
        "ld-android.so",
};

#define BOX_XDL_SYSTEM_LIBRARY_LIMIT 2

#define BOX_XDL_HANDLE_UNSET 0
#define BOX_XDL_HANDLE_READY 1
#define BOX_XDL_HANDLE_MISSING 2

typedef struct box_xdl_handle_slot {
    _Atomic(void *) handle;
    _Atomic int state;
} box_xdl_handle_slot_t;

static box_xdl_handle_slot_t g_handle_slots[BOX_XDL_SYSTEM_LIBRARY_COUNT];
static pthread_mutex_t g_handle_mutex = PTHREAD_MUTEX_INITIALIZER;

static int system_library_index(const char *lib_name) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        return 0;
    }
    for (int i = 0; i < BOX_XDL_SYSTEM_LIBRARY_COUNT; ++i) {
        if (strcmp(lib_name, g_system_libraries[i]) == 0) {
            return i;
        }
    }
    return -1;
}

bool box_xdl_is_system_library(const char *lib_name) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        return false;
    }
    return system_library_index(lib_name) >= 0;
}

void *box_xdl_system_handle(const char *lib_name) {
    const int index = system_library_index(lib_name);
    if (index < 0) {
        return box_xdl_open(lib_name, XDL_DEFAULT);
    }

    box_xdl_handle_slot_t *slot = &g_handle_slots[index];
    const int state = atomic_load_explicit(&slot->state, memory_order_acquire);
    if (state == BOX_XDL_HANDLE_READY) {
        return atomic_load_explicit(&slot->handle, memory_order_acquire);
    }
    if (state == BOX_XDL_HANDLE_MISSING) {
        return NULL;
    }

    pthread_mutex_lock(&g_handle_mutex);
    void *handle = NULL;
    if (atomic_load_explicit(&slot->state, memory_order_relaxed) == BOX_XDL_HANDLE_UNSET) {
        handle = xdl_open(g_system_libraries[index], XDL_DEFAULT);
        atomic_store_explicit(&slot->handle, handle, memory_order_release);
        atomic_store_explicit(&slot->state,
                              handle != NULL ? BOX_XDL_HANDLE_READY : BOX_XDL_HANDLE_MISSING,
                              memory_order_release);
    } else {
        handle = atomic_load_explicit(&slot->handle, memory_order_acquire);
    }
    pthread_mutex_unlock(&g_handle_mutex);
    return handle;
}

bool box_xdl_probe_loadable(const char *lib_name) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        return false;
    }

    void *handle = xdl_open(lib_name, XDL_DEFAULT);
    if (handle != NULL) {
        xdl_close(handle);
        return true;
    }

    handle = xdl_open(lib_name, XDL_TRY_FORCE_LOAD);
    if (handle == NULL) {
        return false;
    }
    xdl_close(handle);
    return true;
}

void *box_xdl_sym_export(void *handle, const char *symbol, size_t *symbol_size) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    return xdl_sym(handle, symbol, symbol_size);
}

void *box_xdl_sym_hidden(void *handle, const char *symbol, size_t *symbol_size) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    return xdl_dsym(handle, symbol, symbol_size);
}

void *box_xdl_sym(void *handle, const char *symbol, size_t *symbol_size) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    void *address = box_xdl_sym_export(handle, symbol, symbol_size);
    if (address != NULL) {
        return address;
    }
    return box_xdl_sym_hidden(handle, symbol, symbol_size);
}

void *box_xdl_system_sym(const char *symbol, size_t *symbol_size) {
    if (symbol == NULL || symbol[0] == '\0') {
        return NULL;
    }
    if (symbol_size != NULL) {
        *symbol_size = 0;
    }

    for (int i = 0; i < BOX_XDL_SYSTEM_LIBRARY_LIMIT; ++i) {
        void *handle = box_xdl_system_handle(g_system_libraries[i]);
        if (handle == NULL) {
            continue;
        }
        void *address = box_xdl_sym_export(handle, symbol, symbol_size);
        if (address != NULL) {
            return address;
        }
    }
    return NULL;
}

void *box_xdl_linker_sym(const char *symbol, size_t *symbol_size) {
    if (symbol == NULL || symbol[0] == '\0') {
        return NULL;
    }
    if (symbol_size != NULL) {
        *symbol_size = 0;
    }

    for (int i = BOX_XDL_SYSTEM_LIBRARY_LIMIT; i < BOX_XDL_SYSTEM_LIBRARY_COUNT; ++i) {
        void *handle = box_xdl_system_handle(g_system_libraries[i]);
        if (handle == NULL) {
            continue;
        }
        void *address = box_xdl_sym(handle, symbol, symbol_size);
        if (address != NULL) {
            return address;
        }
    }
    return NULL;
}

static void *lookup_once(const char *lib_name, const char *symbol, size_t *symbol_size,
                         void *(*finder)(void *, const char *, size_t *)) {
    if (lib_name == NULL || lib_name[0] == '\0' || symbol == NULL || symbol[0] == '\0') {
        LOGE("xdl: lookup called without library name or symbol");
        return NULL;
    }
    if (symbol_size != NULL) {
        *symbol_size = 0;
    }

    void *handle = box_xdl_open(lib_name, XDL_DEFAULT);
    if (handle == NULL) {
        return NULL;
    }

    void *address = finder(handle, symbol, symbol_size);
    box_xdl_close(handle);

    if (address == NULL) {
        LOGW("xdl: symbol %s not found in %s", symbol, lib_name);
    }
    return address;
}

void *box_xdl_lookup(const char *lib_name, const char *symbol, size_t *symbol_size) {
    return lookup_once(lib_name, symbol, symbol_size, box_xdl_sym);
}

void *box_xdl_lookup_export(const char *lib_name, const char *symbol, size_t *symbol_size) {
    return lookup_once(lib_name, symbol, symbol_size, box_xdl_sym_export);
}

void *box_xdl_lookup_hidden(const char *lib_name, const char *symbol, size_t *symbol_size) {
    return lookup_once(lib_name, symbol, symbol_size, box_xdl_sym_hidden);
}

// xdl_addr's cache is a lockless list; serialize access with a static mutex.
static pthread_mutex_t g_addr_mutex = PTHREAD_MUTEX_INITIALIZER;

bool box_xdl_address_info(void *address, xdl_info_t *info) {
    if (address == NULL || info == NULL) {
        return false;
    }
    static void *cache = NULL;

    pthread_mutex_lock(&g_addr_mutex);
    const bool found = xdl_addr(address, info, &cache) != 0;
    pthread_mutex_unlock(&g_addr_mutex);
    return found;
}

bool box_xdl_library_info(void *handle, const char **path, uintptr_t *load_bias,
                          const void **phdr, size_t *phnum) {
    if (handle == NULL) {
        return false;
    }
    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (xdl_info(handle, XDL_DI_DLINFO, &info) != 0 || info.dli_fname == NULL) {
        return false;
    }
    if (path != NULL) {
        *path = info.dli_fname;
    }
    if (load_bias != NULL) {
        *load_bias = (uintptr_t)info.dli_fbase;
    }
    if (phdr != NULL) {
        *phdr = (const void *)info.dlpi_phdr;
    }
    if (phnum != NULL) {
        *phnum = info.dlpi_phnum;
    }
    return true;
}

int box_xdl_iterate(int (*callback)(struct dl_phdr_info *info, size_t size, void *data),
                    void *data, int flags) {
    if (callback == NULL) {
        return 0;
    }
    return xdl_iterate_phdr(callback, data, flags);
}

typedef struct {
    const char *target;
    bool found;
} loaded_query_t;

static int is_loaded_callback(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    loaded_query_t *query = (loaded_query_t *)data;
    if (info == NULL || info->dlpi_name == NULL) {
        return 0;
    }
    const char *name = box_util_base_name(info->dlpi_name);
    if (name == NULL || strcmp(name, query->target) != 0) {
        return 0;
    }
    query->found = true;
    return 1;
}

bool box_xdl_is_loaded(const char *lib_name) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        return false;
    }
    const char *target = box_util_base_name(lib_name);
    if (target == NULL || target[0] == '\0') {
        return false;
    }

    loaded_query_t query;
    query.target = target;
    query.found = false;
    box_xdl_iterate(is_loaded_callback, &query, XDL_FULL_PATHNAME);
    return query.found;
}

typedef struct box_xdl_main_lookup {
    void *phdr;
    size_t phnum;
    uintptr_t load_bias;
    bool found;
} box_xdl_main_lookup_t;

static int main_executable_callback(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_xdl_main_lookup_t *lookup = (box_xdl_main_lookup_t *)data;
    if (info == NULL || lookup == NULL) {
        return 1;
    }
    if (info->dlpi_name != NULL && info->dlpi_name[0] != '\0') {
        return 0;
    }
    lookup->phdr = (void *)info->dlpi_phdr;
    lookup->phnum = (size_t)info->dlpi_phnum;
    lookup->load_bias = (uintptr_t)info->dlpi_addr;
    lookup->found = true;
    return 1;
}

bool box_xdl_main_executable(void **phdr, size_t *phnum, uintptr_t *load_bias) {
    box_xdl_main_lookup_t lookup;
    memset(&lookup, 0, sizeof(lookup));
    dl_iterate_phdr(main_executable_callback, &lookup);
    if (!lookup.found) {
        return false;
    }
    if (phdr != NULL) {
        *phdr = lookup.phdr;
    }
    if (phnum != NULL) {
        *phnum = lookup.phnum;
    }
    if (load_bias != NULL) {
        *load_bias = lookup.load_bias;
    }
    return true;
}
