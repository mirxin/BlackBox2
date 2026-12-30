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
#include "io/io.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "common/util.h"

static void copy_string(char *out, size_t capacity, const char *value) {
    if (out == NULL || capacity == 0) {
        return;
    }
    const size_t length = value == NULL ? 0 : strlen(value);
    if (length >= capacity) {
        out[0] = '\0';
        return;
    }
    memcpy(out, value, length + 1);
}

typedef struct resolve_scratch {
    char base[PATH_MAX];
    char real[PATH_MAX];
} box_io_resolve_scratch_t;

static _Thread_local box_io_resolve_scratch_t g_resolve_scratch;

static bool reverse_base_into(const char *raw, char *out, size_t out_size) {
    if (box_io_reverse_redirect_into(raw, out, out_size)) {
        return true;
    }
    copy_string(out, out_size, raw);
    if (out[0] == '\0') {
        errno = ENAMETOOLONG;
        return false;
    }
    return true;
}

static bool join_path(const char *base, const char *relative, char *out, size_t out_size) {
    const size_t base_length = strlen(base);
    const size_t relative_length = strlen(relative);
    const bool at_root = base_length == 1 && base[0] == '/';
    if (base_length + (at_root ? 0 : 1) + relative_length >= out_size) {
        errno = ENAMETOOLONG;
        return false;
    }
    memcpy(out, base, base_length);
    size_t offset = base_length;
    if (!at_root) {
        out[offset++] = '/';
    }
    memcpy(out + offset, relative, relative_length + 1);
    return true;
}

bool box_io_resolve_at_path_into(int dirfd, const char *pathname, char *out,
                                 size_t out_size) {
    if (pathname == NULL || out == NULL || out_size == 0) {
        errno = EINVAL;
        return false;
    }
    const size_t path_length = strlen(pathname);
    if (path_length == 0) {
        errno = ENOENT;
        return false;
    }
    if (pathname[0] == '/') {
        if (path_length >= out_size) {
            errno = ENAMETOOLONG;
            return false;
        }
        memcpy(out, pathname, path_length + 1);
        return true;
    }

    char *base = g_resolve_scratch.base;
    char *real = g_resolve_scratch.real;
    if (dirfd == AT_FDCWD) {
        if (sys_getcwd(real, PATH_MAX) == NULL) {
            return false;
        }
    } else {
        if (dirfd < 0) {
            errno = EBADF;
            return false;
        }
        char proc[64];
        static const char g_fd_proc_prefix[] = "/proc/self/fd/";
        const size_t prefix_length = sizeof(g_fd_proc_prefix) - 1;
        memcpy(proc, g_fd_proc_prefix, prefix_length);
        box_util_format_decimal(dirfd, proc + prefix_length,
                                sizeof(proc) - prefix_length);
        const ssize_t length = sys_readlink(proc, real, PATH_MAX - 1);
        if (length <= 0) {
            if (length == 0) {
                errno = ENOENT;
            }
            return false;
        }
        if ((size_t)length >= PATH_MAX) {
            errno = ENAMETOOLONG;
            return false;
        }
        real[length] = '\0';
        static const char g_deleted_suffix[] = " (deleted)";
        const size_t suffix_length = sizeof(g_deleted_suffix) - 1;
        const size_t real_length = (size_t)length;
        if (real_length > suffix_length &&
            strcmp(real + real_length - suffix_length, g_deleted_suffix) == 0) {
            errno = ENOENT;
            return false;
        }
    }

    if (!reverse_base_into(real, base, PATH_MAX)) {
        return false;
    }
    return join_path(base, pathname, out, out_size);
}

mode_t box_io_take_open_mode(int flags, va_list args) {
    if (flags & (O_CREAT | O_TMPFILE)) {
        return (mode_t)va_arg(args, int);
    }
    return 0;
}

int box_io_open_flags_from_fopen_mode(const char *mode) {
    if (mode == NULL || mode[0] == '\0') {
        return O_RDONLY;
    }
    const bool plus = strchr(mode, '+') != NULL;
    int flags = 0;
    switch (mode[0]) {
        case 'r':
            flags = plus ? O_RDWR : O_RDONLY;
            break;
        case 'w':
            flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
            break;
        case 'a':
            flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
            break;
        default:
            return O_RDONLY;
    }
    for (const char *cursor = mode + 1; *cursor != '\0'; ++cursor) {
        if (*cursor == 'e') {
            flags |= O_CLOEXEC;
        } else if (*cursor == 'x') {
            flags |= O_EXCL;
        }
    }
    return flags;
}

char *box_io_fallback_realpath(const char *path, char *resolved) {
    if (path == NULL || path[0] == '\0') {
        errno = path == NULL ? EINVAL : ENOENT;
        return NULL;
    }

    char *absolute = g_resolve_scratch.real;
    if (path[0] == '/') {
        const size_t path_length = strlen(path);
        if (path_length >= PATH_MAX) {
            errno = ENAMETOOLONG;
            return NULL;
        }
        memcpy(absolute, path, path_length + 1);
    } else {
        if (sys_getcwd(absolute, PATH_MAX) == NULL) {
            return NULL;
        }
        if (!reverse_base_into(absolute, g_resolve_scratch.base, PATH_MAX)) {
            return NULL;
        }
        if (!join_path(g_resolve_scratch.base, path, absolute, PATH_MAX)) {
            return NULL;
        }
    }

    box_util_normalize_path_in_place(absolute);
    if (absolute[0] == '\0') {
        errno = ENOENT;
        return NULL;
    }
    const size_t length = strlen(absolute);
    if (length >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    if (resolved != NULL) {
        memcpy(resolved, absolute, length + 1);
        return resolved;
    }
    return strdup(absolute);
}
