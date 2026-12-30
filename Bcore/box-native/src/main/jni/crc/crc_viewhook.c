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
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "io/io.h"
#include "log.h"

#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
#ifndef STATX_BASIC_STATS
#define STATX_BASIC_STATS 0x000007ffU
#endif
#ifndef SYS_statx
#ifdef __NR_statx
#define SYS_statx __NR_statx
#endif
#endif

static _Atomic bool g_installed;

static bool confirm_image_fd(int fd, size_t *module_out) {
    if (fd < 0 || module_out == NULL) {
        return false;
    }
    static _Thread_local char link[64];
    static _Thread_local char target[PATH_MAX];
    int length = snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (length <= 0 || (size_t)length >= sizeof(link)) {
        return false;
    }
    long count =
            syscall(__NR_readlinkat, AT_FDCWD, link, target, (long)(sizeof(target) - 1));
    if (count <= 0) {
        return false;
    }
    target[count] = '\0';
    size_t module = box_crc_module_index_for_image_path(target);
    if (module == SIZE_MAX) {
        return false;
    }
    *module_out = module;
    return true;
}

static bool read_module_stat(size_t module_index, struct stat *info) {
    if (info == NULL) {
        return false;
    }
    static _Thread_local char path[PATH_MAX];
    if (!box_crc_copy_image_module_path(module_index, path, sizeof(path))) {
        return false;
    }
    struct stat real;
    memset(&real, 0, sizeof(real));
    if (syscall(__NR_newfstatat, AT_FDCWD, path, &real, 0) != 0) {
        return false;
    }
    memcpy(info, &real, sizeof(*info));
    return true;
}

static bool read_module_statx(size_t module_index, struct statx *info) {
    if (info == NULL) {
        return false;
    }
#ifdef SYS_statx
    static _Thread_local char path[PATH_MAX];
    if (!box_crc_copy_image_module_path(module_index, path, sizeof(path))) {
        return false;
    }
    struct statx real;
    memset(&real, 0, sizeof(real));
    if (syscall(SYS_statx, AT_FDCWD, path, 0, STATX_BASIC_STATS, &real) != 0) {
        return false;
    }
    memcpy(info, &real, sizeof(*info));
    return true;
#else
    (void)module_index;
    (void)info;
    return false;
#endif
}

static bool on_fd_stat(int fd, struct stat *info) {
    if (info == NULL) {
        return false;
    }
    if (!box_crc_image_module_size_matches((uint64_t)info->st_size, BOX_CRC_IMAGE_SLACK_BYTES)) {
        return false;
    }
    size_t module = SIZE_MAX;
    if (!confirm_image_fd(fd, &module)) {
        return false;
    }
    return read_module_stat(module, info);
}

static bool on_fd_statx(int fd, struct statx *info) {
    if (info == NULL) {
        return false;
    }
    if ((info->stx_mask & STATX_SIZE) != 0 &&
        !box_crc_image_module_size_matches((uint64_t)info->stx_size,
                                          BOX_CRC_IMAGE_SLACK_BYTES)) {
        return false;
    }
    size_t module = SIZE_MAX;
    if (!confirm_image_fd(fd, &module)) {
        return false;
    }
    return read_module_statx(module, info);
}

static const char *on_path_view(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    if (path[0] == '\0' || strstr(path, ".art_cache_") == NULL) {
        return NULL;
    }
    size_t module = box_crc_module_index_for_image_path(path);
    if (module == SIZE_MAX) {
        return NULL;
    }
    static _Thread_local char view[PATH_MAX];
    if (!box_crc_copy_image_module_path(module, view, sizeof(view))) {
        return NULL;
    }
    return view;
}

static bool on_dirent_hide(const char *name) {
    if (name == NULL) {
        return false;
    }
    static const char g_container_dir[] = ".artwork";
    static const char g_image_prefix[] = ".art_cache_";
    const char *container = box_crc_container_directory();
    if (container != NULL && container[0] != '\0' && strcmp(name, container) == 0) {
        return true;
    }
    const char *dir = g_container_dir;
    const char *item = name;
    while (*dir != '\0' && *dir == *item) {
        ++dir;
        ++item;
    }
    if (*dir == '\0' && *item == '\0') {
        return true;
    }
    const char *prefix = g_image_prefix;
    item = name;
    while (*prefix != '\0' && *prefix == *item) {
        ++prefix;
        ++item;
    }
    return *prefix == '\0';
}

bool box_crc_stat_from_module(size_t module_index, struct stat *info) {
    return read_module_stat(module_index, info);
}

const char *box_crc_image_view_path(const char *path) {
    return on_path_view(path);
}

void box_crc_install_view_filters(void) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return;
    }
    if (box_crc_image_module_count() == 0) {
        LOGW("crc: no target module indexed");
        return;
    }

    box_io_set_fd_stat_filter(&on_fd_stat);
    box_io_set_fd_statx_filter(&on_fd_statx);
    box_io_set_path_view_filter(&on_path_view);
    box_io_set_dirent_hide_filter(&on_dirent_hide);

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("crc: fd view filters installed");
}

bool box_crc_view_filters_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}
