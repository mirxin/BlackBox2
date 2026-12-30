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

#include "binder/binder_parcel.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

typedef const uint8_t *(*box_binder_parcel_data_fn)(const void *);
typedef size_t (*box_binder_parcel_size_fn)(const void *);
typedef size_t (*box_binder_parcel_position_fn)(const void *);
typedef void (*box_binder_parcel_set_position_fn)(const void *, size_t);

#define SYMBOL_PARCEL_DATA "_ZNK7android6Parcel4dataEv"
#define SYMBOL_PARCEL_DATA_SIZE "_ZNK7android6Parcel8dataSizeEv"
#define SYMBOL_PARCEL_DATA_POSITION "_ZNK7android6Parcel12dataPositionEv"
#define SYMBOL_PARCEL_SET_DATA_POSITION "_ZNK7android6Parcel15setDataPositionEm"

static box_binder_parcel_data_fn g_parcel_data = NULL;
static box_binder_parcel_size_fn g_parcel_size = NULL;
static box_binder_parcel_position_fn g_parcel_position = NULL;
static box_binder_parcel_set_position_fn g_parcel_set_position = NULL;
static _Atomic(bool) g_parcel_ready = false;
static pthread_mutex_t g_parcel_mutex = PTHREAD_MUTEX_INITIALIZER;

#define BOX_BINDER_PACK_CHARS(c1, c2, c3, c4)                       \
    ((((uint32_t) (c1)) << 24) | (((uint32_t) (c2)) << 16) |        \
     (((uint32_t) (c3)) << 8) | ((uint32_t) (c4)))

#define BOX_BINDER_PROTOCOL_SYSTEM BOX_BINDER_PACK_CHARS('S', 'Y', 'S', 'T')
#define BOX_BINDER_PROTOCOL_VENDOR BOX_BINDER_PACK_CHARS('V', 'N', 'D', 'R')

bool box_binder_parcel_resolve(void) {
    if (atomic_load_explicit(&g_parcel_ready, memory_order_acquire)) {
        return true;
    }

    bool resolved = false;
    void *handle = NULL;
    box_binder_parcel_data_fn data_fn = NULL;
    box_binder_parcel_size_fn size_fn = NULL;
    box_binder_parcel_position_fn position_fn = NULL;
    box_binder_parcel_set_position_fn set_position_fn = NULL;

    pthread_mutex_lock(&g_parcel_mutex);
    if (atomic_load_explicit(&g_parcel_ready, memory_order_acquire)) {
        resolved = true;
        goto done;
    }

    handle = box_xdl_open("libbinder.so", XDL_DEFAULT);
    if (handle == NULL) {
        LOGW("binder: libbinder.so is not loaded");
        goto done;
    }

    data_fn = (box_binder_parcel_data_fn) box_xdl_sym_export(handle, SYMBOL_PARCEL_DATA, NULL);
    size_fn =
            (box_binder_parcel_size_fn) box_xdl_sym_export(handle, SYMBOL_PARCEL_DATA_SIZE, NULL);
    position_fn = (box_binder_parcel_position_fn)
            box_xdl_sym_export(handle, SYMBOL_PARCEL_DATA_POSITION, NULL);
    set_position_fn = (box_binder_parcel_set_position_fn)
            box_xdl_sym_export(handle, SYMBOL_PARCEL_SET_DATA_POSITION, NULL);
    if (data_fn == NULL || size_fn == NULL || position_fn == NULL ||
        set_position_fn == NULL) {
        LOGE("binder: Parcel accessors missing (data=%p dataSize=%p dataPosition=%p "
             "setDataPosition=%p)",
             (void *) data_fn, (void *) size_fn, (void *) position_fn,
             (void *) set_position_fn);
        goto done;
    }

    g_parcel_data = data_fn;
    g_parcel_size = size_fn;
    g_parcel_position = position_fn;
    g_parcel_set_position = set_position_fn;
    atomic_store_explicit(&g_parcel_ready, true, memory_order_release);
    resolved = true;

done:
    pthread_mutex_unlock(&g_parcel_mutex);
    return resolved;
}

const uint8_t *box_binder_parcel_data(const void *parcel) {
    if (parcel == NULL || !atomic_load_explicit(&g_parcel_ready, memory_order_acquire)) {
        return NULL;
    }
    return g_parcel_data(parcel);
}

size_t box_binder_parcel_size(const void *parcel) {
    if (parcel == NULL || !atomic_load_explicit(&g_parcel_ready, memory_order_acquire)) {
        return 0;
    }
    return g_parcel_size(parcel);
}

size_t box_binder_parcel_position(const void *parcel) {
    if (parcel == NULL || !atomic_load_explicit(&g_parcel_ready, memory_order_acquire)) {
        return 0;
    }
    return g_parcel_position(parcel);
}

void box_binder_parcel_set_position(const void *parcel, size_t position) {
    if (parcel == NULL || !atomic_load_explicit(&g_parcel_ready, memory_order_acquire)) {
        return;
    }
    g_parcel_set_position(parcel, position);
}

static int32_t read_int32(const uint8_t *bytes) {
    int32_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static uint32_t read_uint32(const uint8_t *bytes) {
    uint32_t value;
    memcpy(&value, bytes, sizeof(value));
    return value;
}

static size_t align4(size_t value) {
    return (value + 3u) & ~(size_t) 3u;
}

bool box_binder_parse_header(const uint8_t *data, size_t size,
                             box_binder_transaction_header_t *out) {
    if (out == NULL || data == NULL || size < BOX_BINDER_HEADER_SIZE) {
        return false;
    }

    const uint32_t protocol = read_uint32(data + 8);
    if (protocol != BOX_BINDER_PROTOCOL_SYSTEM && protocol != BOX_BINDER_PROTOCOL_VENDOR) {
        return false;
    }

    const int32_t chars = read_int32(data + BOX_BINDER_ENVELOPE_SIZE);
    if (chars <= 0 || (size_t) chars >= BOX_BINDER_MAX_DESCRIPTOR) {
        return false;
    }

    const size_t text_bytes = (size_t) chars * sizeof(uint16_t);
    const size_t tail = BOX_BINDER_HEADER_SIZE + text_bytes + sizeof(uint16_t);
    if (tail < BOX_BINDER_HEADER_SIZE || tail > size) {
        return false;
    }
    const size_t args_offset = align4(tail);
    if (args_offset < tail || args_offset > size) {
        return false;
    }

    const uint8_t *text = data + BOX_BINDER_HEADER_SIZE;
    if (text[text_bytes] != 0 || text[text_bytes + 1] != 0) {
        return false;
    }

    for (size_t i = 0; i < (size_t) chars; ++i) {
        const uint8_t low = text[i * 2];
        const uint8_t high = text[i * 2 + 1];
        if (high != 0 || low == 0 || low >= 0x80u) {
            return false;
        }
        out->descriptor[i] = (char) low;
    }
    out->descriptor[chars] = '\0';
    out->strict_mode_policy = read_int32(data + 0);
    out->work_source_uid = read_int32(data + 4);
    out->protocol = protocol;
    out->descriptor_chars = (size_t) chars;
    out->args_offset = args_offset;
    return true;
}
