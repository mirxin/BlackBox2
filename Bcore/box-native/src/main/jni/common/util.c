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
#include "common/util.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

void box_util_format_decimal(int value, char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return;
    }
    if (value < 0) {
        value = 0;
    }
    char digits[16];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + value % 10);
        value /= 10;
    } while (value > 0 && count < sizeof(digits));

    size_t written = 0;
    while (count > 0 && written + 1 < capacity) {
        out[written++] = digits[--count];
    }
    out[written] = '\0';
}

const char *box_util_base_name(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

void box_util_normalize_path_in_place(char *path) {
    if (path == NULL) {
        return;
    }
    const bool absolute = path[0] == '/';
    const size_t root_length = absolute ? 1 : 0;
    size_t out = root_length;

    const char *cursor = path;
    while (*cursor != '\0') {
        while (*cursor == '/') {
            ++cursor;
        }
        if (*cursor == '\0') {
            break;
        }
        const char *segment = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            ++cursor;
        }
        const size_t length = (size_t)(cursor - segment);
        if (length == 1 && segment[0] == '.') {
            continue;
        }
        if (length == 2 && segment[0] == '.' && segment[1] == '.') {
            if (out > root_length) {
                --out;
                while (out > root_length && path[out - 1] != '/') {
                    --out;
                }
                if (out > root_length && path[out - 1] == '/') {
                    --out;
                }
            }
            continue;
        }
        if (out > root_length && path[out - 1] != '/') {
            path[out++] = '/';
        }
        memmove(path + out, segment, length);
        out += length;
    }

    if (out == 0 && absolute) {
        path[out++] = '/';
    }
    path[out] = '\0';
}

bool box_util_path_has_parent_segment(const char *path) {
    if (path == NULL) {
        return false;
    }
    const char *cursor = path;
    while (*cursor != '\0') {
        while (*cursor == '/') {
            ++cursor;
        }
        const char *segment = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            ++cursor;
        }
        if (cursor - segment == 2 && segment[0] == '.' && segment[1] == '.') {
            return true;
        }
    }
    return false;
}

bool box_util_pread_exact(int fd, void *buffer, size_t count, off_t offset) {
    if (count == 0) {
        return true;
    }
    if (buffer == NULL) {
        errno = EFAULT;
        return false;
    }
    if (offset < 0) {
        errno = EINVAL;
        return false;
    }
    char *out = (char *)buffer;
    size_t done = 0;
    while (done < count) {
        if ((uint64_t)done > (uint64_t)(INT64_MAX - offset)) {
            errno = EOVERFLOW;
            return false;
        }
        ssize_t n;
        do {
            n = sys_pread(fd, out + done, count - done, offset + (off_t)done);
        } while (n < 0 && errno == EINTR);
        if (n <= 0) {
            return false;
        }
        done += (size_t)n;
    }
    return true;
}

void box_fixed_buffer_init(box_fixed_buffer_t *buf, char *target, size_t size) {
    if (buf == NULL) {
        return;
    }
    buf->buffer = target;
    buf->capacity = size;
    buf->length = 0;
    buf->ok = true;
    if (target == NULL || size == 0) {
        buf->ok = false;
        return;
    }
    target[0] = '\0';
}

bool box_fixed_buffer_append_span(box_fixed_buffer_t *buf, const char *text, size_t count) {
    if (buf == NULL) {
        return false;
    }
    if (!buf->ok || text == NULL || buf->buffer == NULL || buf->length > buf->capacity) {
        if (buf != NULL) {
            buf->ok = false;
        }
        return false;
    }
    if (buf->length >= buf->capacity || count >= buf->capacity - buf->length) {
        buf->ok = false;
        return false;
    }
    memcpy(buf->buffer + buf->length, text, count);
    buf->length += count;
    buf->buffer[buf->length] = '\0';
    return true;
}

bool box_fixed_buffer_append(box_fixed_buffer_t *buf, const char *text) {
    if (text == NULL) {
        if (buf != NULL) {
            buf->ok = false;
        }
        return false;
    }
    return box_fixed_buffer_append_span(buf, text, strlen(text));
}

bool box_fixed_buffer_append_char(box_fixed_buffer_t *buf, char value) {
    return box_fixed_buffer_append_span(buf, &value, 1);
}

bool box_fixed_buffer_append_decimal(box_fixed_buffer_t *buf, int value) {
    char digits[16];
    box_util_format_decimal(value, digits, sizeof(digits));
    return box_fixed_buffer_append(buf, digits);
}
