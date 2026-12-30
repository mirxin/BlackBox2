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

#include "binder/binder_registry.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#include "log.h"

static box_binder_interface_t g_table[BOX_BINDER_MAX_INTERFACES];
static _Atomic(size_t) g_count = 0;
static pthread_mutex_t g_add_mutex = PTHREAD_MUTEX_INITIALIZER;

size_t box_binder_registry_count(void) {
    return atomic_load_explicit(&g_count, memory_order_acquire);
}

ptrdiff_t box_binder_registry_add(const char *descriptor, void *java_token) {
    if (descriptor == NULL || descriptor[0] == '\0') {
        LOGE("binder: refusing to register an empty interface descriptor");
        return -1;
    }
    const size_t length = strnlen(descriptor, BOX_BINDER_MAX_DESCRIPTOR);
    if (length >= BOX_BINDER_MAX_DESCRIPTOR) {
        LOGE("binder: descriptor too long");
        return -1;
    }

    pthread_mutex_lock(&g_add_mutex);

    ptrdiff_t result = -1;
    const size_t count = atomic_load_explicit(&g_count, memory_order_acquire);

    for (size_t i = 0; i < count; ++i) {
        if (g_table[i].descriptor[0] == descriptor[0] &&
            strcmp(g_table[i].descriptor, descriptor) == 0) {
            result = (ptrdiff_t) i;
            goto done;
        }
    }

    if (count >= BOX_BINDER_MAX_INTERFACES) {
        LOGE("binder: interface table is full (%d)", BOX_BINDER_MAX_INTERFACES);
        goto done;
    }

    {
        box_binder_interface_t *entry = &g_table[count];
        memcpy(entry->descriptor, descriptor, length + 1);
        entry->java_token = java_token;
        atomic_store_explicit(&g_count, count + 1, memory_order_release);
    }
    result = (ptrdiff_t) count;

done:
    pthread_mutex_unlock(&g_add_mutex);
    return result;
}

const box_binder_interface_t *box_binder_registry_find(const char *descriptor) {
    if (descriptor == NULL || descriptor[0] == '\0') {
        return NULL;
    }
    const char first = descriptor[0];
    const size_t count = atomic_load_explicit(&g_count, memory_order_acquire);
    for (size_t i = 0; i < count; ++i) {
        if (g_table[i].descriptor[0] == first &&
            strcmp(g_table[i].descriptor, descriptor) == 0) {
            return &g_table[i];
        }
    }
    return NULL;
}
