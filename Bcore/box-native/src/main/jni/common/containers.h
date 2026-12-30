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
#ifndef BOX_COMMON_CONTAINERS_H
#define BOX_COMMON_CONTAINERS_H

#include <pthread.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct box_buf {
    uint8_t *data;
    size_t size;
    size_t capacity;
    bool failed;
} box_buf_t;

// A zero-initialized buffer is a valid empty buffer; failed is sticky.
#define BOX_BUF_INIT {NULL, 0, 0, false}

void box_buf_free(box_buf_t *buf);
void box_buf_reset(box_buf_t *buf);
bool box_buf_ok(const box_buf_t *buf);

bool box_buf_reserve(box_buf_t *buf, size_t additional);

bool box_buf_append(box_buf_t *buf, const void *data, size_t size);
bool box_buf_append_byte(box_buf_t *buf, uint8_t value);
bool box_buf_append_cstr(box_buf_t *buf, const char *text);
bool box_buf_append_fmt(box_buf_t *buf, const char *format, ...);

void box_buf_move(box_buf_t *dst, box_buf_t *src);

const char *box_buf_cstr(box_buf_t *buf);

uint8_t *box_buf_release(box_buf_t *buf, size_t *size);

#define BOX_STRSET_MAX_KEY 256
#define BOX_STRSET_MIN_SLOTS 64

// Open-addressing set; keys are copied and must be shorter than BOX_STRSET_MAX_KEY.
typedef struct box_strset {
    char *keys;
    uint8_t *used;
    size_t slots;
    size_t count;
    pthread_mutex_t *lock;
} box_strset_t;

void box_strset_init(box_strset_t *set);
void box_strset_destroy(box_strset_t *set);

bool box_strset_add(box_strset_t *set, const char *key);
bool box_strset_contains(const box_strset_t *set, const char *key);
void box_strset_clear(box_strset_t *set);

bool box_strset_add_locked(box_strset_t *set, const char *key);
bool box_strset_contains_locked(box_strset_t *set, const char *key);

bool box_strset_pop(box_strset_t *set, char *out, size_t capacity);

typedef struct box_name_list {
    char *items;
    size_t count;
    size_t count_capacity;
    size_t item_capacity;
    bool owned;
} box_name_list_t;

#define BOX_NAME_LIST_INIT {NULL, 0, 0, 0, false}

// Names are never truncated: push fails if the item does not fit.
void box_name_list_bind(box_name_list_t *list, char *storage, size_t count_capacity,
                        size_t item_capacity);

bool box_name_list_acquire(box_name_list_t *list, size_t count_capacity, size_t item_capacity);
void box_name_list_release(box_name_list_t *list);

void box_name_list_clear(box_name_list_t *list);

bool box_name_list_push(box_name_list_t *list, const char *text);
bool box_name_list_push_span(box_name_list_t *list, const char *text, size_t length);

const char *box_name_list_at(const box_name_list_t *list, size_t index);
size_t box_name_list_count(const box_name_list_t *list);

size_t box_name_list_copy(box_name_list_t *dst, const box_name_list_t *src);

bool box_name_list_contains(const box_name_list_t *list, const char *text);

typedef struct box_ptr_list {
    void **items;
    size_t count;
    size_t capacity;
} box_ptr_list_t;

#define BOX_PTR_LIST_INIT {NULL, 0, 0}

bool box_ptr_list_push(box_ptr_list_t *list, void *item);
void box_ptr_list_remove_at(box_ptr_list_t *list, size_t index);
void box_ptr_list_clear(box_ptr_list_t *list);

#ifdef __cplusplus
}
#endif

#endif
