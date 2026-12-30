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
#include "link/link.h"

#include <pthread.h>
#include <stdlib.h>

#include "log.h"

typedef struct link_registry_entry {
    int32_t function_id;
    box_link_handler_t handler;
} link_registry_entry_t;

static pthread_mutex_t g_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static link_registry_entry_t *g_registry = NULL;
static size_t g_registry_count = 0;
static size_t g_registry_capacity = 0;

static bool registry_reserve_locked(size_t wanted) {
    if (wanted <= g_registry_capacity) {
        return true;
    }
    size_t next = g_registry_capacity == 0 ? 8 : g_registry_capacity * 2;
    while (next < wanted) {
        if (next > SIZE_MAX / 2) {
            return false;
        }
        next *= 2;
    }
    if (next > SIZE_MAX / sizeof(*g_registry)) {
        return false;
    }
    link_registry_entry_t *entries =
            (link_registry_entry_t *)realloc(g_registry, next * sizeof(*entries));
    if (entries == NULL) {
        LOGE("link: out of memory growing the handler table");
        return false;
    }
    g_registry = entries;
    g_registry_capacity = next;
    return true;
}

static link_registry_entry_t *find_locked(int32_t function_id) {
    for (size_t i = 0; i < g_registry_count; ++i) {
        if (g_registry[i].function_id == function_id) {
            return &g_registry[i];
        }
    }
    return NULL;
}

bool box_link_register_handler(int32_t function_id, box_link_handler_t handler) {
    if (handler == NULL) {
        return false;
    }
    pthread_mutex_lock(&g_registry_mutex);
    link_registry_entry_t *existing = find_locked(function_id);
    if (existing != NULL) {
        LOGW("link: handler for function %d replaced", function_id);
        existing->handler = handler;
        pthread_mutex_unlock(&g_registry_mutex);
        return true;
    }
    if (!registry_reserve_locked(g_registry_count + 1)) {
        pthread_mutex_unlock(&g_registry_mutex);
        return false;
    }
    g_registry[g_registry_count].function_id = function_id;
    g_registry[g_registry_count].handler = handler;
    ++g_registry_count;
    pthread_mutex_unlock(&g_registry_mutex);
    return false;
}

bool box_link_dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                               box_buf_t *reply) {
    if ((data == NULL && size > 0) || size > BOX_LINK_MAX_PAYLOAD) {
        return false;
    }
    box_link_handler_t handler = NULL;
    pthread_mutex_lock(&g_registry_mutex);
    link_registry_entry_t *entry = find_locked(function_id);
    if (entry != NULL) {
        handler = entry->handler;
    }
    pthread_mutex_unlock(&g_registry_mutex);

    if (handler == NULL) {
        LOGW("link: no handler registered for function %d", function_id);
        return false;
    }

    static const uint8_t k_empty = 0;
    const bool ok = handler(data != NULL ? data : &k_empty, size, reply);
    if (!ok && reply != NULL) {
        box_buf_reset(reply);
    }
    return ok;
}
