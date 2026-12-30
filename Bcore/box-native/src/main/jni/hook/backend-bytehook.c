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
#include "hook/backends.h"

#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <bytehook.h>

#include "config/config.h"
#include "log.h"
#include "syscall/syscall.h"

#define BOX_HOOK_BYTEHOOK_SYMBOL_MAX 255

static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static _Atomic(bool) g_ready = false;

typedef struct box_hook_task_record {
    char symbol[BOX_HOOK_BYTEHOOK_SYMBOL_MAX + 1];
    _Atomic(size_t) patched;
    _Atomic(size_t) candidates;
} box_hook_task_record_t;

static void refresh_self_libraries(void) {
    if (!atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return;
    }
    for (size_t i = 0; i < box_config_self_library_count(); ++i) {
        const char *library = box_config_self_library_at(i);
        if (library != NULL) {
            (void) bytehook_add_ignore(library);
        }
    }
}

static void hooked_callback(bytehook_stub_t stub, int status_code,
                            const char *caller_path_name, const char *sym_name,
                            void *new_func, void *prev_func, void *arg) {
    box_hook_task_record_t *record = (box_hook_task_record_t *) arg;
    (void) stub;
    (void) caller_path_name;
    (void) sym_name;
    (void) new_func;
    (void) prev_func;
    if (status_code == BYTEHOOK_STATUS_CODE_OK) {
        atomic_fetch_add_explicit(&record->patched, 1, memory_order_relaxed);
    }
}

#if !BOX_HOOK_PLT_SCOPE_ALL
static bool caller_allowed(const char *caller_path_name, void *arg) {
    box_hook_task_record_t *record = (box_hook_task_record_t *) arg;
    if (caller_path_name == NULL || caller_path_name[0] == '[') {
        return false;
    }
    if (!box_syscall_is_app_so_path(caller_path_name)) {
        return false;
    }
    atomic_fetch_add_explicit(&record->candidates, 1, memory_order_relaxed);
    return true;
}
#endif

static void bytehook_init_once(void) {
    if (!box_hook_shadowhook_prepare()) {
        LOGE("hook backend: shadowhook_init failed; PLT hook disabled");
        return;
    }

    const int status = bytehook_init(BYTEHOOK_MODE_MANUAL, false);
    if (status != BYTEHOOK_STATUS_CODE_OK) {
        LOGE("hook backend: bytehook_init failed: %d", status);
        return;
    }
    if (bytehook_get_mode() != BYTEHOOK_MODE_MANUAL) {
        return;
    }

    for (size_t i = 0; i < box_config_self_library_count(); ++i) {
        const char *library = box_config_self_library_at(i);
        if (library != NULL) {
            (void) bytehook_add_ignore(library);
        }
    }

    atomic_store_explicit(&g_ready, true, memory_order_release);
    box_config_set_publish_listener(&refresh_self_libraries);
}

static bool ensure_initialized(void) {
    pthread_once(&g_init_once, bytehook_init_once);
    return atomic_load_explicit(&g_ready, memory_order_acquire);
}

static bytehook_stub_t create_task(box_hook_task_record_t *record,
                                   const box_hook_install_t *request) {
    if (request->replacement == NULL || record->symbol[0] == '\0') {
        return NULL;
    }
    void *replacement = (void *) request->replacement;
#if BOX_HOOK_PLT_SCOPE_ALL
    return bytehook_hook_all(request->callee, record->symbol, replacement,
                             &hooked_callback, record);
#else
    return bytehook_hook_partial(&caller_allowed, record, request->callee, record->symbol,
                                 replacement, &hooked_callback, record);
#endif
}

bool box_hook_bytehook_prepare(void) {
    return ensure_initialized();
}

size_t box_hook_bytehook_install(const box_hook_install_t *request, bool *registered) {
    if (registered != NULL) {
        *registered = false;
    }
    if (request == NULL || request->symbol == NULL) {
        return 0;
    }
    if (!ensure_initialized()) {
        return 0;
    }

    box_hook_task_record_t *record = (box_hook_task_record_t *) calloc(1, sizeof(*record));
    if (record == NULL) {
        LOGE("hook plt: out of memory for %s", request->symbol);
        return 0;
    }
    const size_t symbol_length = strnlen(request->symbol, sizeof(record->symbol));
    if (symbol_length == 0 || symbol_length >= sizeof(record->symbol)) {
        LOGE("hook plt: invalid symbol name: %s", request->symbol);
        free(record);
        return 0;
    }
    memcpy(record->symbol, request->symbol, symbol_length + 1);

    bytehook_stub_t stub = create_task(record, request);

    if (stub != NULL && request->callee != NULL &&
        atomic_load_explicit(&record->patched, memory_order_relaxed) == 0 &&
        atomic_load_explicit(&record->candidates, memory_order_relaxed) > 0) {
        bytehook_unhook(stub);
        atomic_store_explicit(&record->patched, 0, memory_order_relaxed);
        atomic_store_explicit(&record->candidates, 0, memory_order_relaxed);

        box_hook_install_t retry = *request;
        retry.callee = NULL;
        bytehook_stub_t retried = create_task(record, &retry);
        if (retried == NULL) {
            LOGE("hook plt: %s retry failed", request->symbol);
            return 0;
        }
        stub = retried;
    }

    if (stub == NULL) {
        LOGE("hook plt: unable to register task for %s", request->symbol);
        free(record);
        return 0;
    }
    if (registered != NULL) {
        *registered = true;
    }

    if (request->publish != NULL && request->target != NULL) {
        if (request->target == (void *) request->replacement) {
            LOGE("hook plt: %s: refusing to publish the replacement itself as the "
                 "original implementation",
                 request->symbol);
        } else {
            request->publish((dobby_dummy_func_t) request->target, request->context);
        }
    }

    return atomic_load_explicit(&record->patched, memory_order_relaxed);
}
