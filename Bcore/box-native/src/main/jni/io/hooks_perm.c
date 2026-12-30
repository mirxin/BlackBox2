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
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

int hooked_chmod(const char *pathname, mode_t mode) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_chmod_fn original = (box_io_chmod_fn)box_hook_slot_get(&g_io_chmod);
    if (original != NULL) {
        return original(path, mode);
    }
    return sys_chmod(path, mode);
}

int hooked_fchmod(int fd, mode_t mode) {
    box_io_fchmod_fn original = (box_io_fchmod_fn)box_hook_slot_get(&g_io_fchmod);
    if (original != NULL) {
        return original(fd, mode);
    }
    return sys_fchmod(fd, mode);
}

int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_fchmodat_fn original = (box_io_fchmodat_fn)box_hook_slot_get(&g_io_fchmodat);
    if (original != NULL) {
        return original(at.dirfd, path, mode, flags);
    }
    return sys_fchmodat(at.dirfd, path, mode, flags);
}

// original 会逐组件调 lstat/readlink 覆盖环形槽，故输入必须写进本函数独立的 TLS 缓冲。
char *hooked_realpath(const char *path, char *resolved) {
    box_io_realpath_fn original = (box_io_realpath_fn)box_hook_slot_get(&g_io_realpath);
    if (original == NULL) {
        return box_io_fallback_realpath(path, resolved);
    }

    static _Thread_local char g_mapped[PATH_MAX];
    const char *path_final = box_io_apply_redirect_into(path, g_mapped, sizeof(g_mapped));

    char *result = original(path_final, resolved);
    if (result == NULL) {
        return NULL;
    }

    static _Thread_local char g_reversed[PATH_MAX];
    if (!box_io_reverse_redirect_into(result, g_reversed, sizeof(g_reversed))) {
        return result;
    }

    if (resolved != NULL) {
        const size_t length = strnlen(g_reversed, PATH_MAX - 1);
        memcpy(resolved, g_reversed, length);
        resolved[length] = '\0';
        return resolved;
    }

    char *duplicate = strdup(g_reversed);
    if (duplicate == NULL) {
        return result;
    }
    free(result);
    return duplicate;
}
