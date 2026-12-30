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
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

static char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == NULL) {
        return NULL;
    }

    const char *reversed = box_io_reverse_redirect_buf(raw);
    if (reversed == NULL) {
        return raw;
    }

    if (buf != NULL) {
        const size_t length = strlen(reversed);
        if (length >= size) {
            errno = ERANGE;
            return NULL;
        }
        memcpy(buf, reversed, length + 1);
        return buf;
    }

    char *duplicate = strdup(reversed);
    if (duplicate == NULL) {
        return raw;
    }
    free(raw);
    return duplicate;
}

int hooked_chdir(const char *pathname) {
    box_io_chdir_fn original = (box_io_chdir_fn)box_hook_slot_get(&g_io_chdir);
    if (pathname == NULL) {
        return original != NULL ? original(pathname) : sys_chdir(pathname);
    }

    const int entry_errno = errno;
    const char *path = box_io_apply_redirect_buf(pathname);
    int result = original != NULL ? original(path) : sys_chdir(path);
    if (result != 0 && errno == ENOENT && path != pathname) {
        result = original != NULL ? original(pathname) : sys_chdir(pathname);
        if (result == 0) {
            errno = entry_errno;
        }
    }
    return result;
}

char *hooked_getcwd(char *buf, size_t size) {
    box_io_getcwd_fn original = (box_io_getcwd_fn)box_hook_slot_get(&g_io_getcwd);
    char *raw = original != NULL ? original(buf, size) : sys_getcwd(buf, size);
    return reverse_getcwd_result(raw, buf, size);
}

char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    if (size > buflen) {
        errno = ERANGE;
        return NULL;
    }
    box_io_getcwd_chk_fn original = (box_io_getcwd_chk_fn)box_hook_slot_get(&g_io_getcwd_chk);
    char *raw = original != NULL ? original(buf, size, buflen) : sys_getcwd(buf, size);
    return reverse_getcwd_result(raw, buf, size);
}
