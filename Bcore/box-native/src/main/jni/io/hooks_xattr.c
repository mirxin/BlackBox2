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
#include <stdint.h>

#include "common/syscall_util.h"
#include "io/io.h"

ssize_t hooked_getxattr(const char *pathname, const char *name, void *value, size_t size) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_getxattr_fn original = (box_io_getxattr_fn)box_hook_slot_get(&g_io_getxattr);
    if (original != NULL) {
        return original(path, name, value, size);
    }
    return sys_getxattr(path, name, value, size);
}

ssize_t hooked_lgetxattr(const char *pathname, const char *name, void *value, size_t size) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_getxattr_fn original = (box_io_getxattr_fn)box_hook_slot_get(&g_io_lgetxattr);
    if (original != NULL) {
        return original(path, name, value, size);
    }
    return sys_lgetxattr(path, name, value, size);
}

ssize_t hooked_setxattr(const char *pathname, const char *name, const void *value,
                        size_t size, int flags) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_setxattr_fn original = (box_io_setxattr_fn)box_hook_slot_get(&g_io_setxattr);
    if (original != NULL) {
        return original(path, name, value, size, flags);
    }
    return sys_setxattr(path, name, value, size, flags);
}

ssize_t hooked_lsetxattr(const char *pathname, const char *name, const void *value,
                         size_t size, int flags) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_setxattr_fn original = (box_io_setxattr_fn)box_hook_slot_get(&g_io_lsetxattr);
    if (original != NULL) {
        return original(path, name, value, size, flags);
    }
    return sys_lsetxattr(path, name, value, size, flags);
}

ssize_t hooked_listxattr(const char *pathname, char *list, size_t size) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_listxattr_fn original = (box_io_listxattr_fn)box_hook_slot_get(&g_io_listxattr);
    if (original != NULL) {
        return original(path, list, size);
    }
    return sys_listxattr(path, list, size);
}

ssize_t hooked_llistxattr(const char *pathname, char *list, size_t size) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_listxattr_fn original = (box_io_listxattr_fn)box_hook_slot_get(&g_io_llistxattr);
    if (original != NULL) {
        return original(path, list, size);
    }
    return sys_llistxattr(path, list, size);
}

int hooked_removexattr(const char *pathname, const char *name) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_removexattr_fn original =
            (box_io_removexattr_fn)box_hook_slot_get(&g_io_removexattr);
    if (original != NULL) {
        return original(path, name);
    }
    return sys_removexattr(path, name);
}

int hooked_lremovexattr(const char *pathname, const char *name) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_removexattr_fn original =
            (box_io_removexattr_fn)box_hook_slot_get(&g_io_lremovexattr);
    if (original != NULL) {
        return original(path, name);
    }
    return sys_lremovexattr(path, name);
}

int hooked_inotify_add_watch(int fd, const char *pathname, uint32_t mask) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_inotify_add_watch_fn original =
            (box_io_inotify_add_watch_fn)box_hook_slot_get(&g_io_inotify_add_watch);
    if (original != NULL) {
        return original(fd, path, mask);
    }
    return sys_inotify_add_watch(fd, path, mask);
}
