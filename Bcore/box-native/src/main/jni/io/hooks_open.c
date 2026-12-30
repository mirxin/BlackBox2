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
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "io/io.h"

static bool valid_mode(const char *mode) {
    if (mode != NULL && mode[0] != '\0') {
        return true;
    }
    errno = EINVAL;
    return false;
}

// 交还的新 fd 必须把 fdsan 陈旧属主清成 unowned。
static int adopt_fd(int fd) {
    if (fd >= 0) {
        sys_fd_forget_owner(fd);
    }
    return fd;
}

static FILE *reopen_without_trampoline(const char *pathname, const char *mode, FILE *stream) {
    const int fd = sys_open(pathname, box_io_open_flags_from_fopen_mode(mode), 0666);
    if (fd < 0) {
        return NULL;
    }
    if (stream == NULL) {
        FILE *file = fdopen(fd, mode);
        if (file == NULL) {
            sys_close(fd);
        }
        return file;
    }

    fflush(stream);
    const int target = fileno(stream);
    if (target < 0) {
        sys_close(fd);
        errno = EBADF;
        return NULL;
    }
    if (target != fd) {
        if (sys_dup2(fd, target) < 0) {
            const int error = errno;
            sys_close(fd);
            errno = error;
            return NULL;
        }
        sys_close(fd);
    }
    clearerr(stream);
    return stream;
}

int hooked_open(const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = box_io_take_open_mode(flags, args);
    va_end(args);

    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_open_fn original =
            (box_io_open_fn)box_hook_slot_get2(&g_io_open, &g_io_open64);
    if (original != NULL) {
        return adopt_fd(original(path, flags, mode));
    }
    return sys_open(path, flags, mode);
}

int hooked_openat(int dirfd, const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = box_io_take_open_mode(flags, args);
    va_end(args);

    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_filter_open_path(box_io_at_path_view_path(&at), flags);

    box_io_openat_fn original =
            (box_io_openat_fn)box_hook_slot_get2(&g_io_openat, &g_io_openat64);
    if (original != NULL) {
        return adopt_fd(original(at.dirfd, path, flags, mode));
    }
    return sys_openat(at.dirfd, path, flags, mode);
}

int hooked_open_fortify(const char *pathname, int flags) {
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_open_fortify_fn original =
            (box_io_open_fortify_fn)box_hook_slot_get(&g_io_open_fortify);
    if (original != NULL) {
        return adopt_fd(original(path, flags));
    }
    return sys_open(path, flags, 0);
}

int hooked_openat_fortify(int dirfd, const char *pathname, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_filter_open_path(box_io_at_path_view_path(&at), flags);

    box_io_openat_fortify_fn original =
            (box_io_openat_fortify_fn)box_hook_slot_get(&g_io_openat_fortify);
    if (original != NULL) {
        return adopt_fd(original(at.dirfd, path, flags));
    }
    return sys_openat(at.dirfd, path, flags, 0);
}

FILE *hooked_fopen(const char *pathname, const char *mode) {
    if (!valid_mode(mode)) {
        return NULL;
    }
    const int flags = box_io_open_flags_from_fopen_mode(mode);
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_fopen_fn original = (box_io_fopen_fn)box_hook_slot_get2(&g_io_fopen, &g_io_fopen64);
    if (original != NULL) {
        return original(path, mode);
    }

    const int fd = sys_open(path, flags, 0666);
    if (fd < 0) {
        return NULL;
    }
    FILE *file = fdopen(fd, mode);
    if (file == NULL) {
        sys_close(fd);
    }
    return file;
}

FILE *hooked_freopen(const char *pathname, const char *mode, FILE *stream) {
    if (!valid_mode(mode)) {
        return NULL;
    }
    box_io_freopen_fn original =
            (box_io_freopen_fn)box_hook_slot_get2(&g_io_freopen, &g_io_freopen64);
    if (pathname == NULL) {
        if (original != NULL) {
            return original(NULL, mode, stream);
        }
        errno = ENOSYS;
        return NULL;
    }

    const int flags = box_io_open_flags_from_fopen_mode(mode);
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);
    if (original != NULL) {
        return original(path, mode, stream);
    }
    return reopen_without_trampoline(path, mode, stream);
}

int hooked_creat(const char *pathname, mode_t mode) {
    const int flags = O_CREAT | O_WRONLY | O_TRUNC;
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_creat_fn original = (box_io_creat_fn)box_hook_slot_get2(&g_io_creat, &g_io_creat64);
    if (original != NULL) {
        return adopt_fd(original(path, mode));
    }
    return sys_open(path, flags, mode);
}
