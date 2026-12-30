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

#include "common/syscall_util.h"
#include "io/io.h"

#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif

static const char *view_path(const char *path) {
    const char *mapped = box_io_filter_path_view(path);
    return mapped != NULL ? mapped : path;
}

int hooked_access(const char *pathname, int mode) {
    const char *path = view_path(box_io_apply_redirect_buf(pathname));

    box_io_access_fn original = (box_io_access_fn)box_hook_slot_get(&g_io_access);
    if (original != NULL) {
        return original(path, mode);
    }
    return sys_access(path, mode);
}

int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = view_path(box_io_at_path_view_path(&at));

    box_io_faccessat_fn original = (box_io_faccessat_fn)box_hook_slot_get(&g_io_faccessat);
    if (original != NULL) {
        return original(at.dirfd, path, mode, flags);
    }
    return sys_faccessat(at.dirfd, path, mode, flags);
}

int hooked_stat(const char *pathname, struct stat *buf) {
    const char *path = view_path(box_io_apply_redirect_buf(pathname));

    box_io_stat_fn original = (box_io_stat_fn)box_hook_slot_get2(&g_io_stat, &g_io_stat64);
    if (original != NULL) {
        return original(path, buf);
    }
    return sys_fstatat(AT_FDCWD, path, buf, 0);
}

int hooked_lstat(const char *pathname, struct stat *buf) {
    const char *path = view_path(box_io_apply_redirect_buf(pathname));

    box_io_stat_fn original = (box_io_stat_fn)box_hook_slot_get2(&g_io_lstat, &g_io_lstat64);
    if (original != NULL) {
        return original(path, buf);
    }
    return sys_fstatat(AT_FDCWD, path, buf, AT_SYMLINK_NOFOLLOW);
}

int hooked_fstat(int fd, struct stat *buf) {
    box_io_fstat_fn original = (box_io_fstat_fn)box_hook_slot_get2(&g_io_fstat, &g_io_fstat64);
    const int result = original != NULL ? original(fd, buf)
                                        : sys_fstatat(fd, "", buf, AT_EMPTY_PATH);
    if (result == 0) {
        box_io_filter_fd_stat(fd, buf);
    }
    return result;
}

int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = view_path(box_io_at_path_view_path(&at));

    box_io_fstatat_fn original =
            (box_io_fstatat_fn)box_hook_slot_get2(&g_io_fstatat, &g_io_fstatat64);
    const int result = original != NULL ? original(at.dirfd, path, buf, flags)
                                        : sys_fstatat(at.dirfd, path, buf, flags);
    if (result == 0 && (flags & AT_EMPTY_PATH) != 0 && (path == NULL || path[0] == '\0')) {
        box_io_filter_fd_stat(at.dirfd, buf);
    }
    return result;
}

int hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                 struct statx *buf) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = view_path(box_io_at_path_view_path(&at));

    box_io_statx_fn original = (box_io_statx_fn)box_hook_slot_get(&g_io_statx);
    const int result = original != NULL ? original(at.dirfd, path, flags, mask, buf)
                                        : sys_statx(at.dirfd, path, flags, mask, buf);
    if (result == 0 && (flags & AT_EMPTY_PATH) != 0 && (path == NULL || path[0] == '\0')) {
        box_io_filter_fd_statx(at.dirfd, buf);
    }
    return result;
}

int hooked_statfs(const char *pathname, struct statfs *buf) {
    const char *path = view_path(box_io_apply_redirect_buf(pathname));

    box_io_statfs_fn original =
            (box_io_statfs_fn)box_hook_slot_get2(&g_io_statfs, &g_io_statfs64);
    if (original != NULL) {
        return original(path, buf);
    }
    return sys_statfs(path, buf);
}

int hooked_statvfs(const char *pathname, struct statvfs *buf) {
    const char *path = view_path(box_io_apply_redirect_buf(pathname));

    box_io_statvfs_fn original =
            (box_io_statvfs_fn)box_hook_slot_get2(&g_io_statvfs, &g_io_statvfs64);
    if (original != NULL) {
        return original(path, buf);
    }
    return sys_statvfs(path, buf);
}

long hooked_pathconf(const char *pathname, int name) {
    const char *path = view_path(box_io_apply_redirect_buf(pathname));

    box_io_pathconf_fn original = (box_io_pathconf_fn)box_hook_slot_get(&g_io_pathconf);
    if (original != NULL) {
        return original(path, name);
    }
    errno = ENOSYS;
    return -1;
}
