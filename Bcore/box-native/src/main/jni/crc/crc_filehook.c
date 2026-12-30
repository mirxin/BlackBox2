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

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "io/io.h"
#include "log.h"
#include "syscall/syscall.h"

static _Atomic bool g_installed;
static _Atomic int g_hit_logs;
#define BOX_CRC_HIT_LOG_LIMIT 8

static void log_redirect(const char *source, const char *path, const char *image) {
    if (atomic_fetch_add_explicit(&g_hit_logs, 1, memory_order_relaxed) < BOX_CRC_HIT_LOG_LIMIT) {
        LOGI("crc: %s(%s) -> %s", source, path, image);
    } else {
        LOGD("crc: %s(%s) -> %s", source, path, image);
    }
}

static bool is_plain_read(int flags) {
    if ((flags & O_ACCMODE) != O_RDONLY) {
        return false;
    }
    return (flags & (O_CREAT | O_TRUNC | O_EXCL)) == 0;
}

static bool is_proc_map_files_path(const char *path) {
    const char *tail = strstr(path, "/map_files/");
    return tail != NULL && tail[11] != '\0';
}

static const char *resolve_relative_path(int dirfd, const char *path, char *buffer,
                                         size_t size) {
    if (dirfd == AT_FDCWD || buffer == NULL || size < 2) {
        return NULL;
    }

    char link[64];
    int length = snprintf(link, sizeof(link), "/proc/self/fd/%d", dirfd);
    if (length <= 0 || (size_t)length >= sizeof(link)) {
        return NULL;
    }

    long count = syscall(__NR_readlinkat, AT_FDCWD, link, buffer, (long)(size - 1));
    if (count <= 0) {
        return NULL;
    }
    buffer[count] = '\0';

    const char *deleted = strstr(buffer, " (deleted)");
    if (deleted != NULL) {
        buffer[deleted - buffer] = '\0';
    }

    size_t base = strlen(buffer);
    if (base == 0 || buffer[0] != '/') {
        return NULL;
    }

    size_t path_length = strlen(path);
    if (buffer[base - 1] == '/') {
        if (path_length >= size - base) {
            return NULL;
        }
        memcpy(buffer + base, path, path_length + 1);
    } else {
        if (path_length >= size - base - 1) {
            return NULL;
        }
        buffer[base] = '/';
        memcpy(buffer + base + 1, path, path_length + 1);
    }
    return buffer;
}

static size_t match_module(int dirfd, const char *path, int flags) {
    if (path == NULL || path[0] == '\0' || !is_plain_read(flags)) {
        return SIZE_MAX;
    }

    char resolved[PATH_MAX];
    if (path[0] != '/') {
        const char *absolute = resolve_relative_path(dirfd, path, resolved, sizeof(resolved));
        if (absolute == NULL) {
            return SIZE_MAX;
        }
        path = absolute;
    }

    bool under_proc = strncmp(path, "/proc/", 6) == 0;
    bool via_map_files = under_proc && is_proc_map_files_path(path);
    if (under_proc && !via_map_files) {
        return SIZE_MAX;
    }

    if (!via_map_files) {
        const char *slash = strrchr(path, '/');
        const char *base = slash != NULL ? slash + 1 : path;
        if (!box_crc_image_module_name_matches(base)) {
            return SIZE_MAX;
        }

        size_t direct = box_crc_find_image_module(path);
        if (direct != SIZE_MAX) {
            return direct;
        }
    }

    struct stat st;
    memset(&st, 0, sizeof(st));
    if (syscall(__NR_newfstatat, AT_FDCWD, path, &st, 0) != 0) {
        return SIZE_MAX;
    }
    return box_crc_find_image_module_by_identity((uint64_t)st.st_dev, (uint64_t)st.st_ino);
}

static bool read_user_path(uintptr_t address, char *out, size_t capacity) {
    if (address == 0 || out == NULL || capacity < 2) {
        return false;
    }
    size_t copied = box_syscall_read_self_memory(address, out, capacity - 1);
    if (copied == 0 || copied >= capacity || memchr(out, '\0', copied) == NULL) {
        return false;
    }
    out[copied] = '\0';
    return true;
}

static _Thread_local char g_svc_path[PATH_MAX];

static void on_svc_openat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == NULL) {
        return;
    }
    if ((int)context->general.regs.x8 != (int)__NR_openat) {
        return;
    }

    int dirfd = (int)context->general.regs.x0;
    uintptr_t path_address = (uintptr_t)context->general.regs.x1;
    int flags = (int)context->general.regs.x2;
    if (!read_user_path(path_address, g_svc_path, sizeof(g_svc_path))) {
        return;
    }

    size_t module = match_module(dirfd, g_svc_path, flags);
    if (module == SIZE_MAX) {
        return;
    }

    const char *image = box_crc_refresh_image_file(module);
    if (image == NULL) {
        return;
    }

    context->general.regs.x1 = (uint64_t)(uintptr_t)image;
    log_redirect("raw openat", g_svc_path, image);
}

static const char *on_open_path(const char *path, int flags) {
    size_t module = match_module(AT_FDCWD, path, flags);
    if (module == SIZE_MAX) {
        return NULL;
    }
    const char *image = box_crc_refresh_image_file(module);
    if (image != NULL) {
        log_redirect("open", path, image);
    }
    return image;
}

size_t box_crc_find_redirect_module(int dirfd, const char *path, int flags) {
    return match_module(dirfd, path, flags);
}

void box_crc_install_file_hooks(void) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return;
    }
    if (box_crc_image_module_count() == 0) {
        LOGW("crc: no target module indexed");
        return;
    }

    box_crc_prepare_image_files();

    bool svc_ready = box_syscall_register_svc_observer((int)__NR_openat, &on_svc_openat);
    box_crc_install_svc_bridge();
    box_io_set_open_path_filter(&on_open_path);
    box_crc_install_view_filters();

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("crc: file redirect installed (%zu container(s), raw svc=%s, fd view=%s)",
         box_crc_ready_image_file_count(), svc_ready ? "on" : "off",
         box_crc_view_filters_installed() ? "on" : "off");

    char module_path[PATH_MAX];
    if (!box_crc_copy_image_module_path(0, module_path, sizeof(module_path))) {
        return;
    }

    int fd = open(module_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        LOGW("crc: self-test open(%s) failed: %s", module_path, strerror(errno));
        return;
    }
    char link_path[64];
    char raw_target[PATH_MAX];
    snprintf(link_path, sizeof(link_path), "/proc/self/fd/%d", fd);
    long raw = syscall(__NR_readlinkat, AT_FDCWD, link_path, raw_target,
                       (long)(sizeof(raw_target) - 1));
    if (raw > 0) {
        raw_target[raw] = '\0';
    } else {
        raw_target[0] = '\0';
    }

    char view_target[PATH_MAX];
    ssize_t n = readlink(link_path, view_target, sizeof(view_target) - 1);
    if (n > 0) {
        view_target[n] = '\0';
    } else {
        view_target[0] = '\0';
    }

    struct stat st;
    memset(&st, 0, sizeof(st));
    bool stat_ok = fstat(fd, &st) == 0;
    LOGI("crc: self-test open(%s) -> fd=%d kernel=%s view=%s fstat_size=%lld",
         module_path, fd, raw_target, view_target,
         stat_ok ? (long long)st.st_size : -1LL);
    close(fd);
}

bool box_crc_file_hooks_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}
