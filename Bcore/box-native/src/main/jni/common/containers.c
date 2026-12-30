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
#include "common/containers.h"

#include <stdlib.h>
#include <string.h>

void box_buf_free(box_buf_t *buf) {
    if (buf == NULL) {
        return;
    }
    free(buf->data);
    buf->data = NULL;
    buf->size = 0;
    buf->capacity = 0;
    buf->failed = false;
}

void box_buf_reset(box_buf_t *buf) {
    if (buf == NULL) {
        return;
    }
    buf->size = 0;
    buf->failed = false;
}

bool box_buf_ok(const box_buf_t *buf) {
    return buf == NULL || !buf->failed;
}

bool box_buf_reserve(box_buf_t *buf, size_t additional) {
    if (buf == NULL) {
        return false;
    }
    if (buf->failed) {
        return false;
    }
    if (buf->capacity > 0 && buf->data == NULL) {
        buf->failed = true;
        return false;
    }
    if (buf->size > buf->capacity) {
        buf->failed = true;
        return false;
    }
    if (additional <= buf->capacity - buf->size) {
        return true;
    }
    if (additional > SIZE_MAX - buf->size) {
        buf->failed = true;
        return false;
    }

    const size_t needed = buf->size + additional;
    size_t next = buf->capacity == 0 ? 64 : buf->capacity;
    while (next < needed) {
        if (next > SIZE_MAX / 2) {
            next = needed;
            break;
        }
        next *= 2;
    }

    uint8_t *data = (uint8_t *)realloc(buf->data, next);
    if (data == NULL) {
        buf->failed = true;
        return false;
    }
    buf->data = data;
    buf->capacity = next;
    return true;
}

bool box_buf_append(box_buf_t *buf, const void *data, size_t size) {
    if (buf == NULL) {
        return false;
    }
    if (size == 0) {
        return !buf->failed;
    }
    if (data == NULL) {
        buf->failed = true;
        return false;
    }
    if (!box_buf_reserve(buf, size)) {
        return false;
    }
    memcpy(buf->data + buf->size, data, size);
    buf->size += size;
    return true;
}

bool box_buf_append_byte(box_buf_t *buf, uint8_t value) {
    return box_buf_append(buf, &value, 1);
}

bool box_buf_append_cstr(box_buf_t *buf, const char *text) {
    if (text == NULL) {
        return box_buf_ok(buf);
    }
    return box_buf_append(buf, text, strlen(text));
}

bool box_buf_append_fmt(box_buf_t *buf, const char *format, ...) {
    if (buf == NULL || format == NULL) {
        return false;
    }
    if (buf->failed) {
        return false;
    }

    va_list args;
    va_start(args, format);
    va_list probe;
    va_copy(probe, args);
    const int wanted = vsnprintf(NULL, 0, format, probe);
    va_end(probe);
    if (wanted < 0) {
        va_end(args);
        buf->failed = true;
        return false;
    }
    const size_t length = (size_t)wanted;
    if (!box_buf_reserve(buf, length + 1)) {
        va_end(args);
        return false;
    }
    const int written = vsnprintf((char *)buf->data + buf->size, length + 1, format, args);
    va_end(args);
    if (written < 0) {
        buf->failed = true;
        return false;
    }
    buf->size += length;
    return true;
}

void box_buf_move(box_buf_t *dst, box_buf_t *src) {
    if (dst == NULL || src == NULL || dst == src) {
        return;
    }
    box_buf_free(dst);
    *dst = *src;
    src->data = NULL;
    src->size = 0;
    src->capacity = 0;
    src->failed = false;
}

const char *box_buf_cstr(box_buf_t *buf) {
    if (buf == NULL) {
        return "";
    }
    if (buf->failed) {
        return "";
    }
    if (!box_buf_reserve(buf, 1)) {
        return "";
    }
    buf->data[buf->size] = '\0';
    return (const char *)buf->data;
}

uint8_t *box_buf_release(box_buf_t *buf, size_t *size) {
    if (buf == NULL) {
        if (size != NULL) {
            *size = 0;
        }
        return NULL;
    }
    uint8_t *data = buf->data;
    if (size != NULL) {
        *size = buf->failed ? 0 : buf->size;
    }
    if (buf->failed) {
        free(data);
        data = NULL;
    }
    buf->data = NULL;
    buf->size = 0;
    buf->capacity = 0;
    buf->failed = false;
    return data;
}

#define STRSET_EMPTY 0
#define STRSET_FULL 1
#define STRSET_TOMBSTONE 2

static size_t strset_hash(const char *key) {
    size_t hash = 2166136261u;
    while (*key != '\0') {
        hash ^= (size_t)(unsigned char)*key;
        hash *= 16777619u;
        ++key;
    }
    return hash;
}

void box_strset_init(box_strset_t *set) {
    if (set == NULL) {
        return;
    }
    memset(set, 0, sizeof(*set));
}

void box_strset_destroy(box_strset_t *set) {
    if (set == NULL) {
        return;
    }
    free(set->keys);
    free(set->used);
    if (set->lock != NULL) {
        pthread_mutex_destroy(set->lock);
        free(set->lock);
    }
    memset(set, 0, sizeof(*set));
}

static bool strset_grow(box_strset_t *set, size_t new_slots) {
    if (new_slots < BOX_STRSET_MIN_SLOTS || new_slots > SIZE_MAX / BOX_STRSET_MAX_KEY ||
        new_slots > SIZE_MAX / sizeof(uint8_t)) {
        return false;
    }
    char *keys = (char *)calloc(new_slots, BOX_STRSET_MAX_KEY);
    if (keys == NULL) {
        return false;
    }
    uint8_t *used = (uint8_t *)calloc(new_slots, 1);
    if (used == NULL) {
        free(keys);
        return false;
    }

    const size_t mask = new_slots - 1;
    for (size_t i = 0; i < set->slots; ++i) {
        if (set->used[i] != STRSET_FULL) {
            continue;
        }
        const char *key = set->keys + i * BOX_STRSET_MAX_KEY;
        size_t index = strset_hash(key) & mask;
        while (used[index] != STRSET_EMPTY) {
            index = (index + 1) & mask;
        }
        used[index] = STRSET_FULL;
        memcpy(keys + index * BOX_STRSET_MAX_KEY, key, BOX_STRSET_MAX_KEY);
    }

    free(set->keys);
    free(set->used);
    set->keys = keys;
    set->used = used;
    set->slots = new_slots;
    return true;
}

static size_t strset_lookup(const box_strset_t *set, const char *key, size_t hash,
                            size_t *free_slot) {
    if (set->slots == 0) {
        if (free_slot != NULL) {
            *free_slot = 0;
        }
        return SIZE_MAX;
    }
    const size_t mask = set->slots - 1;
    const size_t start = hash & mask;
    size_t first_free = SIZE_MAX;
    for (size_t probe = 0; probe < set->slots; ++probe) {
        const size_t index = (start + probe) & mask;
        const uint8_t state = set->used[index];
        if (state == STRSET_EMPTY) {
            if (free_slot != NULL) {
                *free_slot = first_free != SIZE_MAX ? first_free : index;
            }
            return SIZE_MAX;
        }
        if (state == STRSET_FULL &&
            strcmp(set->keys + index * BOX_STRSET_MAX_KEY, key) == 0) {
            return index;
        }
        if (state == STRSET_TOMBSTONE && first_free == SIZE_MAX) {
            first_free = index;
        }
    }
    if (free_slot != NULL) {
        *free_slot = first_free;
    }
    return SIZE_MAX;
}

bool box_strset_add(box_strset_t *set, const char *key) {
    if (set == NULL || key == NULL) {
        return false;
    }
    const size_t length = strlen(key);
    if (length >= BOX_STRSET_MAX_KEY) {
        return false;
    }

    const size_t hash = strset_hash(key);
    if (strset_lookup(set, key, hash, NULL) != SIZE_MAX) {
        return false;
    }
    if (set->slots == 0 || (set->count + 1) * 2 >= set->slots) {
        if (set->slots == 0) {
            if (!strset_grow(set, BOX_STRSET_MIN_SLOTS)) {
                return false;
            }
        } else {
            if (set->slots > SIZE_MAX / 2) {
                return false;
            }
            if (!strset_grow(set, set->slots * 2)) {
                return false;
            }
        }
    }

    size_t slot = SIZE_MAX;
    if (strset_lookup(set, key, hash, &slot) != SIZE_MAX || slot == SIZE_MAX) {
        return false;
    }
    memcpy(set->keys + slot * BOX_STRSET_MAX_KEY, key, length + 1);
    set->used[slot] = STRSET_FULL;
    ++set->count;
    return true;
}

bool box_strset_contains(const box_strset_t *set, const char *key) {
    if (set == NULL || key == NULL || set->slots == 0) {
        return false;
    }
    return strset_lookup(set, key, strset_hash(key), NULL) != SIZE_MAX;
}

void box_strset_clear(box_strset_t *set) {
    if (set == NULL) {
        return;
    }
    if (set->used != NULL) {
        memset(set->used, STRSET_EMPTY, set->slots);
    }
    set->count = 0;
}

static pthread_mutex_t *strset_ensure_lock(box_strset_t *set) {
    pthread_mutex_t *lock = __atomic_load_n(&set->lock, __ATOMIC_ACQUIRE);
    if (lock != NULL) {
        return lock;
    }
    lock = (pthread_mutex_t *)calloc(1, sizeof(*lock));
    if (lock == NULL) {
        return NULL;
    }
    if (pthread_mutex_init(lock, NULL) != 0) {
        free(lock);
        return NULL;
    }
    pthread_mutex_t *expected = NULL;
    if (!__atomic_compare_exchange_n(&set->lock, &expected, lock, false,
                                     __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
        pthread_mutex_destroy(lock);
        free(lock);
        return expected;
    }
    return lock;
}

bool box_strset_add_locked(box_strset_t *set, const char *key) {
    if (set == NULL) {
        return false;
    }
    pthread_mutex_t *lock = strset_ensure_lock(set);
    if (lock == NULL) {
        return false;
    }
    pthread_mutex_lock(lock);
    const bool added = box_strset_add(set, key);
    pthread_mutex_unlock(lock);
    return added;
}

bool box_strset_contains_locked(box_strset_t *set, const char *key) {
    if (set == NULL) {
        return false;
    }
    pthread_mutex_t *lock = strset_ensure_lock(set);
    if (lock == NULL) {
        return false;
    }
    pthread_mutex_lock(lock);
    const bool found = box_strset_contains(set, key);
    pthread_mutex_unlock(lock);
    return found;
}

bool box_strset_pop(box_strset_t *set, char *out, size_t capacity) {
    if (set == NULL || out == NULL || capacity == 0 || set->count == 0) {
        return false;
    }
    for (size_t i = 0; i < set->slots; ++i) {
        if (set->used[i] != STRSET_FULL) {
            continue;
        }
        const char *key = set->keys + i * BOX_STRSET_MAX_KEY;
        const size_t length = strlen(key);
        if (length >= capacity) {
            memcpy(out, key, capacity - 1);
            out[capacity - 1] = '\0';
        } else {
            memcpy(out, key, length + 1);
        }
        set->used[i] = STRSET_TOMBSTONE;
        --set->count;
        return true;
    }
    return false;
}

void box_name_list_bind(box_name_list_t *list, char *storage, size_t count_capacity,
                        size_t item_capacity) {
    if (list == NULL) {
        return;
    }
    memset(list, 0, sizeof(*list));
    if (storage == NULL || count_capacity == 0 || item_capacity == 0 ||
        count_capacity > SIZE_MAX / item_capacity) {
        return;
    }
    list->items = storage;
    list->count_capacity = count_capacity;
    list->item_capacity = item_capacity;
    memset(storage, 0, count_capacity * item_capacity);
}

bool box_name_list_acquire(box_name_list_t *list, size_t count_capacity, size_t item_capacity) {
    if (list == NULL) {
        return false;
    }
    if (count_capacity == 0 || item_capacity == 0) {
        box_name_list_release(list);
        list->count_capacity = count_capacity;
        list->item_capacity = item_capacity;
        return true;
    }
    if (list->owned && list->items != NULL && list->count_capacity == count_capacity &&
        list->item_capacity == item_capacity) {
        box_name_list_clear(list);
        return true;
    }
    if (count_capacity > SIZE_MAX / item_capacity) {
        return false;
    }
    char *items = (char *)calloc(count_capacity, item_capacity);
    if (items == NULL) {
        return false;
    }
    box_name_list_release(list);
    list->items = items;
    list->count = 0;
    list->count_capacity = count_capacity;
    list->item_capacity = item_capacity;
    list->owned = true;
    return true;
}

void box_name_list_release(box_name_list_t *list) {
    if (list == NULL) {
        return;
    }
    if (list->owned) {
        free(list->items);
    }
    memset(list, 0, sizeof(*list));
}

void box_name_list_clear(box_name_list_t *list) {
    if (list == NULL) {
        return;
    }
    list->count = 0;
}

bool box_name_list_push_span(box_name_list_t *list, const char *text, size_t length) {
    if (list == NULL || text == NULL || list->items == NULL || list->item_capacity == 0) {
        return false;
    }
    if (list->count >= list->count_capacity) {
        return false;
    }
    if (length >= list->item_capacity) {
        return false;
    }
    char *slot = list->items + list->count * list->item_capacity;
    memcpy(slot, text, length);
    slot[length] = '\0';
    ++list->count;
    return true;
}

bool box_name_list_push(box_name_list_t *list, const char *text) {
    if (text == NULL) {
        return false;
    }
    return box_name_list_push_span(list, text, strlen(text));
}

const char *box_name_list_at(const box_name_list_t *list, size_t index) {
    if (list == NULL || list->items == NULL || index >= list->count ||
        list->item_capacity == 0) {
        return NULL;
    }
    return list->items + index * list->item_capacity;
}

size_t box_name_list_count(const box_name_list_t *list) {
    return list == NULL ? 0 : list->count;
}

size_t box_name_list_copy(box_name_list_t *dst, const box_name_list_t *src) {
    if (dst == NULL || src == NULL) {
        return 0;
    }
    if (dst == src) {
        return src->count;
    }
    const size_t limit = dst->count_capacity < src->count ? dst->count_capacity : src->count;
    size_t written = 0;
    for (size_t i = 0; i < limit; ++i) {
        const char *name = box_name_list_at(src, i);
        if (name == NULL || !box_name_list_push(dst, name)) {
            break;
        }
        ++written;
    }
    return written;
}

bool box_name_list_contains(const box_name_list_t *list, const char *text) {
    if (list == NULL || text == NULL) {
        return false;
    }
    for (size_t i = 0; i < list->count; ++i) {
        const char *name = box_name_list_at(list, i);
        if (name != NULL && strcmp(name, text) == 0) {
            return true;
        }
    }
    return false;
}

bool box_ptr_list_push(box_ptr_list_t *list, void *item) {
    if (list == NULL) {
        return false;
    }
    if (list->count > list->capacity || (list->capacity > 0 && list->items == NULL)) {
        return false;
    }
    if (list->count < list->capacity) {
        list->items[list->count++] = item;
        return true;
    }
    if (list->capacity > (SIZE_MAX / sizeof(void *)) / 2) {
        return false;
    }
    const size_t next = list->capacity == 0 ? 8 : list->capacity * 2;
    void **items = (void **)realloc(list->items, next * sizeof(void *));
    if (items == NULL) {
        return false;
    }
    list->items = items;
    list->capacity = next;
    list->items[list->count++] = item;
    return true;
}

void box_ptr_list_remove_at(box_ptr_list_t *list, size_t index) {
    if (list == NULL || index >= list->count) {
        return;
    }
    if (index + 1 < list->count) {
        memmove(list->items + index, list->items + index + 1,
                (list->count - index - 1) * sizeof(void *));
    }
    --list->count;
}

void box_ptr_list_clear(box_ptr_list_t *list) {
    if (list == NULL) {
        return;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}
