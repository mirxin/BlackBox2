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

#include <pthread.h>

#include <shadowhook.h>

#include "common/xdl-bridge.h"
#include "log.h"

static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static _Atomic(bool) g_ready = false;

static const char g_probe_library_name[] = "libshadowhook_nothing.so";

static bool probe_library_loadable(void) {
    return box_xdl_probe_loadable(g_probe_library_name);
}

static void log_hook_failure(const char *symbol, int error_number) {
    switch (error_number) {
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_EXIT:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_ENTER:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_REWRITE:
        case SHADOWHOOK_ERRNO_HOOK_DUP:
        case SHADOWHOOK_ERRNO_HOOK_MULTI_DUP:
        case SHADOWHOOK_ERRNO_DUP:
        case SHADOWHOOK_ERRNO_INTERCEPT_DUP:
        case SHADOWHOOK_ERRNO_MODE_CONFLICT:
            return;
        default:
            LOGE("hook inline: %s failed: %d - %s", symbol, error_number,
                 shadowhook_to_errmsg(error_number));
            return;
    }
}

static void shadowhook_init_once(void) {
    const bool previous_debuggable = shadowhook_get_debuggable();
    const int status = shadowhook_init(SHADOWHOOK_MODE_MULTI, false);
    shadowhook_set_debuggable(previous_debuggable);

    if (status != 0) {
        const int error_number = shadowhook_get_errno();
        LOGE("hook backend: shadowhook_init failed: %d - %s", error_number,
             shadowhook_to_errmsg(error_number));
        switch (error_number) {
            case SHADOWHOOK_ERRNO_INIT_LINKER:
                if (probe_library_loadable()) {
                    LOGE("hook backend: %s is loadable, so sh_linker_init() failed "
                         "inside shadowhook (linker arch mismatch or soinfo layout "
                         "scan). PLT hook disabled; falling back to inline",
                         g_probe_library_name);
                } else {
                    LOGE("hook backend: %s is NOT loadable in this process; add it to "
                         "the shim/extraction lists and the APK jniLibs. PLT hook "
                         "disabled; falling back to inline",
                         g_probe_library_name);
                }
                break;
            case SHADOWHOOK_ERRNO_INIT_SAFE:
                LOGE("hook backend: shadowhook's safe module failed (libc symbol "
                     "lookup); PLT hook disabled");
                break;
            case SHADOWHOOK_ERRNO_DISABLED:
                LOGE("hook backend: shadowhook was disabled before init; PLT hook "
                     "disabled");
                break;
            default:
                break;
        }
        return;
    }

    atomic_store_explicit(&g_ready, true, memory_order_release);
}

bool box_hook_shadowhook_prepare(void) {
    pthread_once(&g_init_once, shadowhook_init_once);
    return atomic_load_explicit(&g_ready, memory_order_acquire);
}

box_hook_inline_outcome_t box_hook_shadowhook_install(const box_hook_install_t *request) {
    if (request->target == NULL) {
        LOGE("hook inline: %s: symbol not found", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (request->replacement == NULL) {
        LOGE("hook inline: %s: null replacement", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (!box_hook_shadowhook_prepare()) {
        return BOX_HOOK_INLINE_FAILED;
    }

    void *original = NULL;
    void *stub = shadowhook_hook_func_addr_2(request->target, (void *) request->replacement,
                                             &original, SHADOWHOOK_HOOK_WITH_MULTI_MODE);
    if (stub == NULL) {
        const int error_number = shadowhook_get_errno();
        log_hook_failure(request->symbol, error_number);
        if (error_number == SHADOWHOOK_ERRNO_HOOK_DUP ||
            error_number == SHADOWHOOK_ERRNO_DUP ||
            error_number == SHADOWHOOK_ERRNO_HOOK_MULTI_DUP ||
            error_number == SHADOWHOOK_ERRNO_INTERCEPT_DUP ||
            error_number == SHADOWHOOK_ERRNO_MODE_CONFLICT) {
            return BOX_HOOK_INLINE_HOOKED_BY_OTHER;
        }
        return BOX_HOOK_INLINE_FAILED;
    }
    if (original == NULL || original == request->target) {
        shadowhook_unhook(stub);
        return original == NULL ? BOX_HOOK_INLINE_FAILED : BOX_HOOK_INLINE_HOOKED_BY_OTHER;
    }

    if (request->publish != NULL) {
        request->publish((dobby_dummy_func_t) original, request->context);
    }
    return BOX_HOOK_INLINE_INSTALLED;
}
