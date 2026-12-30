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
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "io/io.h"

// 模板在进入 libc 前替换成虚拟路径；返回后只把尾部随机段等长拷回调用方缓冲。
#define BOX_IO_TEMP_MIN_PLACEHOLDERS 6
#define BOX_IO_TEMP_ATTEMPTS 100
static const char g_temp_alphabet[] =
        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";

typedef struct template_scratch {
    char buffer[PATH_MAX];
    bool in_use;
} box_io_template_scratch_t;

static _Thread_local box_io_template_scratch_t g_template_scratch;

typedef struct template_path {
    char *original;
    bool mapped;
    bool owns_scratch;
    size_t tail;
    size_t placeholders;
    char *buffer;
} box_io_template_path_t;

static void box_io_template_path_init(box_io_template_path_t *path, char *path_template,
                                      int suffix_length) {
    memset(path, 0, sizeof(*path));
    path->original = path_template;
    path->tail = BOX_IO_TEMP_MIN_PLACEHOLDERS;
    path->placeholders = BOX_IO_TEMP_MIN_PLACEHOLDERS;
    if (path_template == NULL) {
        return;
    }

    const size_t length = strnlen(path_template, PATH_MAX);
    if (length >= PATH_MAX) {
        path->tail = 0;
        path->placeholders = 0;
        return;
    }
    size_t suffix = suffix_length > 0 ? (size_t)suffix_length : 0;
    if (suffix > length) {
        suffix = 0;
    }
    size_t cursor = length - suffix;
    while (cursor > 0 && path_template[cursor - 1] == 'X') {
        --cursor;
    }
    path->placeholders = length - suffix - cursor;
    path->tail = path->placeholders + suffix;

    if (g_template_scratch.in_use) {
        return;
    }
    g_template_scratch.in_use = true;
    path->owns_scratch = true;
    path->buffer = g_template_scratch.buffer;
    path->mapped = box_io_apply_redirect_into(path_template, path->buffer, PATH_MAX) ==
                   path->buffer;
}

static void box_io_template_path_deinit(box_io_template_path_t *path) {
    if (path->owns_scratch) {
        g_template_scratch.in_use = false;
    }
}

static char *box_io_template_path_call_path(const box_io_template_path_t *path) {
    return path->mapped ? path->buffer : path->original;
}

static bool box_io_template_path_placeholder_offset(const box_io_template_path_t *path,
                                                    size_t *offset, size_t *count) {
    if (path->placeholders == 0 || count == NULL) {
        return false;
    }
    const char *call_path = path->mapped ? path->buffer : path->original;
    if (call_path == NULL) {
        return false;
    }
    const size_t length = strnlen(call_path, PATH_MAX);
    if (path->tail > length || path->placeholders > path->tail) {
        return false;
    }
    if (offset != NULL) {
        *offset = length - path->tail;
    }
    *count = path->placeholders;
    return true;
}

static void box_io_template_path_commit(const box_io_template_path_t *path) {
    if (!path->mapped || path->original == NULL || path->buffer == NULL || path->tail == 0) {
        return;
    }
    const size_t original_length = strnlen(path->original, PATH_MAX);
    const size_t mapped_length = strnlen(path->buffer, PATH_MAX);
    if (original_length >= PATH_MAX || mapped_length >= PATH_MAX) {
        return;
    }
    if (path->tail > original_length || path->tail > mapped_length) {
        return;
    }
    memcpy(path->original + original_length - path->tail,
           path->buffer + mapped_length - path->tail, path->tail);
}

static unsigned next_random(void) {
    struct timespec now;
    memset(&now, 0, sizeof(now));
    syscall(__NR_clock_gettime, CLOCK_MONOTONIC, &now);
    static _Thread_local unsigned long long state = 0;
    if (state == 0) {
        state = (unsigned long long)now.tv_sec * 1000000007ull ^
                (unsigned long long)now.tv_nsec ^
                ((unsigned long long)syscall(__NR_getpid) << 32) ^
                (unsigned long long)(uintptr_t)&state;
        if (state == 0) {
            state = 0x9E3779B97F4A7C15ull;
        }
    }
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return (unsigned)(state >> 32);
}

static void randomize_placeholders(char *path, size_t offset, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        path[offset + i] = g_temp_alphabet[next_random() % (sizeof(g_temp_alphabet) - 1)];
    }
}

static int create_temp_file(char *path_template, int suffix_length, int flags) {
    if (path_template == NULL) {
        errno = EINVAL;
        return -1;
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, suffix_length);
    char *templ = box_io_template_path_call_path(&path);
    size_t offset = 0;
    size_t count = 0;
    if (!box_io_template_path_placeholder_offset(&path, &offset, &count) ||
        count < BOX_IO_TEMP_MIN_PLACEHOLDERS) {
        errno = EINVAL;
        box_io_template_path_deinit(&path);
        return -1;
    }
    for (int attempt = 0; attempt < BOX_IO_TEMP_ATTEMPTS; ++attempt) {
        randomize_placeholders(templ, offset, count);
        const int fd = sys_openat(AT_FDCWD, templ, flags | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            box_io_template_path_commit(&path);
            box_io_template_path_deinit(&path);
            return fd;
        }
        if (errno != EEXIST) {
            box_io_template_path_deinit(&path);
            return -1;
        }
    }
    errno = EEXIST;
    box_io_template_path_deinit(&path);
    return -1;
}

static char *create_temp_directory(char *path_template) {
    if (path_template == NULL) {
        errno = EINVAL;
        return NULL;
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, 0);
    char *templ = box_io_template_path_call_path(&path);
    size_t offset = 0;
    size_t count = 0;
    if (!box_io_template_path_placeholder_offset(&path, &offset, &count) ||
        count < BOX_IO_TEMP_MIN_PLACEHOLDERS) {
        errno = EINVAL;
        box_io_template_path_deinit(&path);
        return NULL;
    }
    for (int attempt = 0; attempt < BOX_IO_TEMP_ATTEMPTS; ++attempt) {
        randomize_placeholders(templ, offset, count);
        if (sys_mkdirat(AT_FDCWD, templ, 0700) == 0) {
            box_io_template_path_commit(&path);
            box_io_template_path_deinit(&path);
            return path_template;
        }
        if (errno != EEXIST) {
            box_io_template_path_deinit(&path);
            return NULL;
        }
    }
    errno = EEXIST;
    box_io_template_path_deinit(&path);
    return NULL;
}

static char *generate_temp_name(char *path_template) {
    if (path_template == NULL) {
        errno = EINVAL;
        return NULL;
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, 0);
    char *templ = box_io_template_path_call_path(&path);
    size_t offset = 0;
    size_t count = 0;
    if (!box_io_template_path_placeholder_offset(&path, &offset, &count) ||
        count < BOX_IO_TEMP_MIN_PLACEHOLDERS) {
        errno = EINVAL;
        box_io_template_path_deinit(&path);
        return NULL;
    }
    for (int attempt = 0; attempt < BOX_IO_TEMP_ATTEMPTS; ++attempt) {
        randomize_placeholders(templ, offset, count);
        struct stat info;
        memset(&info, 0, sizeof(info));
        if (sys_fstatat(AT_FDCWD, templ, &info, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT) {
                box_io_template_path_commit(&path);
                box_io_template_path_deinit(&path);
                return path_template;
            }
            box_io_template_path_deinit(&path);
            return NULL;
        }
    }
    errno = EEXIST;
    box_io_template_path_deinit(&path);
    return NULL;
}

int hooked_mkstemp(char *path_template) {
    if (path_template == NULL) {
        errno = EINVAL;
        return -1;
    }
    box_io_mkstemp_fn original =
            (box_io_mkstemp_fn)box_hook_slot_get2(&g_io_mkstemp, &g_io_mkstemp64);
    if (original == NULL) {
        return create_temp_file(path_template, 0, O_RDWR);
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, 0);
    const int fd = original(box_io_template_path_call_path(&path));
    box_io_template_path_commit(&path);
    box_io_template_path_deinit(&path);
    return fd;
}

int hooked_mkostemp(char *path_template, int flags) {
    if (path_template == NULL) {
        errno = EINVAL;
        return -1;
    }
    box_io_mkostemp_fn original =
            (box_io_mkostemp_fn)box_hook_slot_get2(&g_io_mkostemp, &g_io_mkostemp64);
    if (original == NULL) {
        return create_temp_file(path_template, 0, flags);
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, 0);
    const int fd = original(box_io_template_path_call_path(&path), flags);
    box_io_template_path_commit(&path);
    box_io_template_path_deinit(&path);
    return fd;
}

int hooked_mkstemps(char *path_template, int suffix_length) {
    if (path_template == NULL) {
        errno = EINVAL;
        return -1;
    }
    box_io_mkstemps_fn original =
            (box_io_mkstemps_fn)box_hook_slot_get2(&g_io_mkstemps, &g_io_mkstemps64);
    if (original == NULL) {
        return create_temp_file(path_template, suffix_length, O_RDWR);
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, suffix_length);
    const int fd = original(box_io_template_path_call_path(&path), suffix_length);
    box_io_template_path_commit(&path);
    box_io_template_path_deinit(&path);
    return fd;
}

int hooked_mkostemps(char *path_template, int suffix_length, int flags) {
    if (path_template == NULL) {
        errno = EINVAL;
        return -1;
    }
    box_io_mkostemps_fn original =
            (box_io_mkostemps_fn)box_hook_slot_get2(&g_io_mkostemps, &g_io_mkostemps64);
    if (original == NULL) {
        return create_temp_file(path_template, suffix_length, flags);
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, suffix_length);
    const int fd = original(box_io_template_path_call_path(&path), suffix_length, flags);
    box_io_template_path_commit(&path);
    box_io_template_path_deinit(&path);
    return fd;
}

char *hooked_mkdtemp(char *path_template) {
    if (path_template == NULL) {
        errno = EINVAL;
        return NULL;
    }
    box_io_mkdtemp_fn original = (box_io_mkdtemp_fn)box_hook_slot_get(&g_io_mkdtemp);
    if (original == NULL) {
        return create_temp_directory(path_template);
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, 0);
    const bool created = original(box_io_template_path_call_path(&path)) != NULL;
    box_io_template_path_commit(&path);
    box_io_template_path_deinit(&path);
    return created ? path_template : NULL;
}

char *hooked_mktemp(char *path_template) {
    if (path_template == NULL) {
        errno = EINVAL;
        return NULL;
    }
    box_io_mktemp_fn original = (box_io_mktemp_fn)box_hook_slot_get(&g_io_mktemp);
    if (original == NULL) {
        return generate_temp_name(path_template);
    }
    box_io_template_path_t path;
    box_io_template_path_init(&path, path_template, 0);
    const bool created = original(box_io_template_path_call_path(&path)) != NULL;
    box_io_template_path_commit(&path);
    box_io_template_path_deinit(&path);
    return created ? path_template : NULL;
}
