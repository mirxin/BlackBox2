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

#include "common/syscall_util.h"
#include "io/io.h"

static bool timeval_to_timespec(const struct timeval *source, struct timespec *target) {
    if (source == NULL) {
        return true;
    }
    if (source->tv_usec < 0 || source->tv_usec >= 1000000) {
        return false;
    }
    target->tv_sec = source->tv_sec;
    target->tv_nsec = source->tv_usec * 1000;
    return true;
}

static bool convert_pair(const struct timeval times[2], struct timespec out[2]) {
    if (times == NULL) {
        return true;
    }
    return timeval_to_timespec(&times[0], &out[0]) &&
           timeval_to_timespec(&times[1], &out[1]);
}

static int utimes_via_syscall(int dirfd, const char *path, const struct timeval times[2],
                              int flags) {
    struct timespec converted[2];
    if (!convert_pair(times, converted)) {
        errno = EINVAL;
        return -1;
    }
    return sys_utimensat(dirfd, path, times == NULL ? NULL : converted, flags);
}

int hooked_chown(const char *pathname, uid_t owner, gid_t group) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_chown_fn original = (box_io_chown_fn)box_hook_slot_get(&g_io_chown);
    if (original != NULL) {
        return original(path, owner, group);
    }
    return sys_chown(path, owner, group);
}

int hooked_lchown(const char *pathname, uid_t owner, gid_t group) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_chown_fn original = (box_io_chown_fn)box_hook_slot_get(&g_io_lchown);
    if (original != NULL) {
        return original(path, owner, group);
    }
    return sys_lchown(path, owner, group);
}

int hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_fchownat_fn original = (box_io_fchownat_fn)box_hook_slot_get(&g_io_fchownat);
    if (original != NULL) {
        return original(at.dirfd, path, owner, group, flags);
    }
    return sys_fchownat(at.dirfd, path, owner, group, flags);
}

int hooked_utime(const char *pathname, const struct utimbuf *times) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_utime_fn original = (box_io_utime_fn)box_hook_slot_get(&g_io_utime);
    if (original != NULL) {
        return original(path, times);
    }
    if (times == NULL) {
        return sys_utimensat(AT_FDCWD, path, NULL, 0);
    }
    const struct timespec converted[2] = {
            {times->actime, 0},
            {times->modtime, 0},
    };
    return sys_utimensat(AT_FDCWD, path, converted, 0);
}

int hooked_utimes(const char *pathname, const struct timeval times[2]) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_utimes_fn original = (box_io_utimes_fn)box_hook_slot_get(&g_io_utimes);
    if (original != NULL) {
        return original(path, times);
    }
    return utimes_via_syscall(AT_FDCWD, path, times, 0);
}

int hooked_lutimes(const char *pathname, const struct timeval times[2]) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_utimes_fn original = (box_io_utimes_fn)box_hook_slot_get(&g_io_lutimes);
    if (original != NULL) {
        return original(path, times);
    }
    return utimes_via_syscall(AT_FDCWD, path, times, AT_SYMLINK_NOFOLLOW);
}

int hooked_futimesat(int dirfd, const char *pathname, const struct timeval times[2]) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_futimesat_fn original = (box_io_futimesat_fn)box_hook_slot_get(&g_io_futimesat);
    if (original != NULL) {
        return original(at.dirfd, path, times);
    }
    return utimes_via_syscall(at.dirfd, path, times, 0);
}

int hooked_utimensat(int dirfd, const char *pathname, const struct timespec times[2],
                     int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_utimensat_fn original = (box_io_utimensat_fn)box_hook_slot_get(&g_io_utimensat);
    if (original != NULL) {
        return original(at.dirfd, path, times, flags);
    }
    return sys_utimensat(at.dirfd, path, times, flags);
}

int hooked_truncate(const char *pathname, off64_t length) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_truncate_fn original =
            (box_io_truncate_fn)box_hook_slot_get2(&g_io_truncate, &g_io_truncate_legacy);
    if (original != NULL) {
        return original(path, length);
    }
    return sys_truncate(path, length);
}
