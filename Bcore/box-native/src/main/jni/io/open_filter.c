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
#include <stdatomic.h>

static _Atomic(box_io_open_path_filter_t) g_open_path_filter = NULL;

void box_io_set_open_path_filter(box_io_open_path_filter_t filter) {
    atomic_store_explicit(&g_open_path_filter, filter, memory_order_release);
}

const char *box_io_filter_open_path(const char *path, int flags) {
    if (path == NULL) {
        return path;
    }
    const int saved_errno = errno;
    box_io_open_path_filter_t filter =
            atomic_load_explicit(&g_open_path_filter, memory_order_acquire);
    if (filter == NULL) {
        errno = saved_errno;
        return path;
    }
    const char *replaced = filter(path, flags);
    errno = saved_errno;
    return replaced != NULL ? replaced : path;
}
