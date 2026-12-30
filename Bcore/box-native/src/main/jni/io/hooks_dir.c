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
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>

#include "common/syscall_util.h"
#include "io/io.h"

#ifndef SYS_getdents64
#ifdef __NR_getdents64
#define SYS_getdents64 __NR_getdents64
#else
#define SYS_getdents64 61
#endif
#endif

typedef int (*box_io_dirent_filter_t)(const struct dirent *);
typedef int (*box_io_dirent_compare_t)(const struct dirent **, const struct dirent **);

static _Thread_local box_io_dirent_compare_t g_pending_compar = NULL;

static int dirent_compare_thunk(const void *left, const void *right) {
    struct dirent *const *left_slot = (struct dirent *const *)left;
    struct dirent *const *right_slot = (struct dirent *const *)right;
    const struct dirent *left_entry = *left_slot;
    const struct dirent *right_entry = *right_slot;
    return g_pending_compar(&left_entry, &right_entry);
}

static int scandir_at(int dirfd, const char *pathname, struct dirent ***name_list,
                      box_io_dirent_filter_t filter, box_io_dirent_compare_t compar) {
    if (name_list == NULL) {
        errno = EINVAL;
        return -1;
    }
    *name_list = NULL;

    const int fd = sys_openat(dirfd, pathname, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    DIR *dir = fdopendir(fd);
    if (dir == NULL) {
        sys_close(fd);
        return -1;
    }

    struct dirent **entries = NULL;
    size_t count = 0;
    size_t capacity = 0;
    int result = 0;

    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (entry == NULL) {
            if (errno != 0) {
                result = -1;
            }
            break;
        }
        if (filter != NULL && filter(entry) == 0) {
            continue;
        }
        if (count >= (size_t)INT_MAX) {
            result = -1;
            errno = EOVERFLOW;
            break;
        }
        if (count == capacity) {
            size_t grown;
            if (capacity == 0) {
                grown = 32;
            } else {
                if (capacity > SIZE_MAX / (2 * sizeof(*entries))) {
                    result = -1;
                    errno = ENOMEM;
                    break;
                }
                grown = capacity * 2;
            }
            struct dirent **resized =
                    (struct dirent **)realloc(entries, grown * sizeof(*entries));
            if (resized == NULL) {
                result = -1;
                errno = ENOMEM;
                break;
            }
            entries = resized;
            capacity = grown;
        }
        const size_t length = ((size_t)entry->d_reclen + 3u) & ~(size_t)3u;
        struct dirent *copy = (struct dirent *)malloc(length);
        if (copy == NULL) {
            result = -1;
            errno = ENOMEM;
            break;
        }
        memcpy(copy, entry, entry->d_reclen);
        entries[count++] = copy;
    }

    const int saved_errno = result != 0 ? errno : 0;
    closedir(dir);

    if (result != 0) {
        for (size_t i = 0; i < count; ++i) {
            free(entries[i]);
        }
        free(entries);
        errno = saved_errno != 0 ? saved_errno : EIO;
        return -1;
    }

    if (compar != NULL && count > 1) {
        box_io_dirent_compare_t previous = g_pending_compar;
        g_pending_compar = compar;
        qsort(entries, count, sizeof(*entries), dirent_compare_thunk);
        g_pending_compar = previous;
    }
    *name_list = entries;
    return (int)count;
}

// 一批全被隐藏不是 EOF；补读用尽才返回 0。
ssize_t hooked_getdents64(int fd, void *dirp, size_t count) {
    box_io_getdents64_fn original =
            (box_io_getdents64_fn)box_hook_slot_get(&g_io_getdents64);

    for (int attempt = 0; attempt <= BOX_IO_DIRENT_FILTER_RETRIES; ++attempt) {
        const ssize_t result =
                original != NULL
                        ? original(fd, dirp, count)
                        : (ssize_t)syscall(SYS_getdents64, fd, dirp, count);
        if (result <= 0) {
            return result;
        }
        const size_t kept = box_io_filter_dirent_buffer(dirp, (size_t)result);
        if (kept != 0) {
            return (ssize_t)kept;
        }
    }
    return 0;
}

DIR *hooked_opendir(const char *pathname) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_opendir_fn original = (box_io_opendir_fn)box_hook_slot_get(&g_io_opendir);
    if (original != NULL) {
        return original(path);
    }

    const int fd = sys_open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return NULL;
    }
    DIR *dir = fdopendir(fd);
    if (dir == NULL) {
        sys_close(fd);
    }
    return dir;
}

int hooked_scandir(const char *pathname, struct dirent ***name_list,
                   box_io_dirent_filter_t filter, box_io_dirent_compare_t compar) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_scandir_fn original =
            (box_io_scandir_fn)box_hook_slot_get2(&g_io_scandir, &g_io_scandir64);
    if (original != NULL) {
        return original(path, name_list, filter, compar);
    }
    return scandir_at(AT_FDCWD, path, name_list, filter, compar);
}

int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                     box_io_dirent_filter_t filter, box_io_dirent_compare_t compar) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_scandirat_fn original =
            (box_io_scandirat_fn)box_hook_slot_get2(&g_io_scandirat, &g_io_scandirat64);
    if (original != NULL) {
        return original(at.dirfd, path, name_list, filter, compar);
    }
    return scandir_at(at.dirfd, path, name_list, filter, compar);
}
