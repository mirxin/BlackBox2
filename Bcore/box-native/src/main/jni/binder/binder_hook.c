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

#include "binder/binder_hook.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>

#include "binder/binder_java.h"
#include "binder/binder_parcel.h"
#include "binder/binder_registry.h"
#include "common/xdl-bridge.h"
#include "hook/hook.h"
#include "log.h"

/* Exported libbinder ABI symbol; must not be renamed. */
#define BOX_BINDER_TRANSACT_SYMBOL \
    "_ZN7android14IPCThreadState8transactEijRKNS_6ParcelEPS1_j"

#define BOX_BINDER_NO_ERROR 0

typedef int32_t (*box_binder_transact_fn)(void *self, int32_t handle, uint32_t code,
                                          const void *data, void *reply, uint32_t flags);

static box_hook_slot_t g_transact = BOX_HOOK_SLOT_INIT;
static box_hook_once_t g_install_once = BOX_HOOK_ONCE_INIT;

static _Atomic(uint64_t) g_transacts = 0;
static _Atomic(uint64_t) g_parsed = 0;
static _Atomic(uint64_t) g_matched = 0;
static _Atomic(uint64_t) g_intercepted = 0;

#define BOX_BINDER_MAX_DEPTH 8
static _Thread_local const char *g_active[BOX_BINDER_MAX_DEPTH];
static _Thread_local size_t g_active_depth = 0;

static bool is_active(const char *descriptor) {
    for (size_t i = 0; i < g_active_depth; ++i) {
        if (g_active[i] == descriptor) {
            return true;
        }
    }
    return false;
}

static void push_active(const char *descriptor) {
    if (g_active_depth < BOX_BINDER_MAX_DEPTH) {
        g_active[g_active_depth++] = descriptor;
    }
}

static void pop_active(void) {
    if (g_active_depth > 0) {
        --g_active_depth;
    }
}

static int32_t forward(void *self, int32_t handle, uint32_t code, const void *data,
                       void *reply, uint32_t flags) {
    box_binder_transact_fn original = (box_binder_transact_fn) box_hook_slot_get(&g_transact);
    if (original == NULL) {
        return -EBADMSG;
    }
    return original(self, handle, code, data, reply, flags);
}

static int32_t hooked_transact(void *self, int32_t handle, uint32_t code, const void *data,
                               void *reply, uint32_t flags) {
    atomic_fetch_add_explicit(&g_transacts, 1, memory_order_relaxed);

    if (!box_binder_java_available() || box_binder_registry_count() == 0) {
        return forward(self, handle, code, data, reply, flags);
    }

    const uint8_t *bytes = box_binder_parcel_data(data);
    const size_t size = box_binder_parcel_size(data);
    if (bytes == NULL || size == 0) {
        return forward(self, handle, code, data, reply, flags);
    }

    box_binder_transaction_header_t header;
    if (!box_binder_parse_header(bytes, size, &header)) {
        return forward(self, handle, code, data, reply, flags);
    }
    atomic_fetch_add_explicit(&g_parsed, 1, memory_order_relaxed);

    const box_binder_interface_t *iface = box_binder_registry_find(header.descriptor);
    if (iface == NULL) {
        return forward(self, handle, code, data, reply, flags);
    }
    atomic_fetch_add_explicit(&g_matched, 1, memory_order_relaxed);

    if (g_active_depth >= BOX_BINDER_MAX_DEPTH || is_active(iface->descriptor)) {
        return forward(self, handle, code, data, reply, flags);
    }

    push_active(iface->descriptor);
    const int handled = box_binder_java_dispatch(iface, code, data, reply, header.args_offset);
    pop_active();

    if (handled != BOX_BINDER_HANDLED) {
        return forward(self, handle, code, data, reply, flags);
    }

    atomic_fetch_add_explicit(&g_intercepted, 1, memory_order_relaxed);
    return BOX_BINDER_NO_ERROR;
}

bool box_binder_hook_ready(void) {
    return box_hook_slot_available(&g_transact);
}

bool box_binder_hook_install(void) {
    if (!box_hook_once_begin(&g_install_once)) {
        return box_binder_hook_ready();
    }

    bool installed = false;
    void *handle = NULL;
    void *target = NULL;

    if (!box_binder_parcel_resolve()) {
        goto done;
    }

    handle = box_xdl_open("libbinder.so", XDL_DEFAULT);
    if (handle == NULL) {
        LOGW("binder: libbinder.so is not loaded");
        goto done;
    }
    target = box_xdl_sym_export(handle, BOX_BINDER_TRANSACT_SYMBOL, NULL);
    if (target == NULL) {
        LOGE("binder: %s not exported by libbinder.so", BOX_BINDER_TRANSACT_SYMBOL);
        goto done;
    }

    const box_hook_install_t request = {
            .symbol = BOX_BINDER_TRANSACT_SYMBOL,
            .callee = "libbinder.so",
            .target = target,
            .replacement = (dobby_dummy_func_t) &hooked_transact,
            .publish = &box_hook_publish_to_slot,
            .context = &g_transact,
            .force_inline = true,
    };
    if (!box_hook_install_request(&request)) {
        LOGE("binder: failed to hook IPCThreadState::transact");
        goto done;
    }
    if (!box_hook_slot_available(&g_transact)) {
        LOGE("binder: transact hooked but the original was not published");
        goto done;
    }

    installed = true;

done:
    box_hook_once_finish(&g_install_once);
    return installed;
}

void box_binder_stats_snapshot(uint64_t *transacts, uint64_t *parsed, uint64_t *matched,
                               uint64_t *intercepted) {
    if (transacts != NULL) {
        *transacts = atomic_load_explicit(&g_transacts, memory_order_relaxed);
    }
    if (parsed != NULL) {
        *parsed = atomic_load_explicit(&g_parsed, memory_order_relaxed);
    }
    if (matched != NULL) {
        *matched = atomic_load_explicit(&g_matched, memory_order_relaxed);
    }
    if (intercepted != NULL) {
        *intercepted = atomic_load_explicit(&g_intercepted, memory_order_relaxed);
    }
}
