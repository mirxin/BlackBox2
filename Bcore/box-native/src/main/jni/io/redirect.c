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
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"

// 每线程定长 TLS 槽；bionic 静态 TLS 来自线程栈，不能随意加大。
#define BOX_IO_PATH_SLOTS 8

static pthread_mutex_t g_config_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_config_user_id = 0;
static int g_config_vpid = -1;
static box_buf_t g_config_internal = BOX_BUF_INIT;
static box_buf_t g_config_external = BOX_BUF_INIT;
static box_buf_t g_config_host = BOX_BUF_INIT;
static _Atomic(const box_io_redirect_snapshot_t *) g_snapshot = NULL;

typedef struct path_arena {
    char slots[BOX_IO_PATH_SLOTS][PATH_MAX];
    size_t next;
} box_io_path_arena_t;

static _Thread_local box_io_path_arena_t g_path_arena;

static char *acquire_path_slot(void) {
    char *slot = g_path_arena.slots[g_path_arena.next];
    g_path_arena.next = (g_path_arena.next + 1) % BOX_IO_PATH_SLOTS;
    return slot;
}

static const char *root_rest(const char *path, const char *root) {
    if (path == NULL || root == NULL || root[0] == '\0' ||
        (root[0] == '/' && root[1] == '\0')) {
        return NULL;
    }
    const size_t length = strlen(root);
    if (strncmp(path, root, length) != 0) {
        return NULL;
    }
    if (path[length] != '\0' && path[length] != '/') {
        return NULL;
    }
    return path + length;
}

static const char *collapse_duplicate_roots(const char *path,
                                            const box_io_redirect_snapshot_t *config) {
    if (path == NULL || config == NULL) {
        return NULL;
    }
    const char *first = root_rest(path, config->internal_prefix);
    if (first == NULL) {
        first = root_rest(path, config->external_prefix);
    }
    if (first == NULL) {
        return NULL;
    }
    if (root_rest(first, config->internal_prefix) == NULL &&
        root_rest(first, config->external_prefix) == NULL) {
        return NULL;
    }
    const char *cursor = path;
    for (;;) {
        const char *rest = root_rest(cursor, config->internal_prefix);
        if (rest == NULL) {
            rest = root_rest(cursor, config->external_prefix);
        }
        if (rest == NULL) {
            break;
        }
        cursor = rest;
    }
    return cursor;
}

static void copy_trimmed(char *out, size_t capacity, const box_buf_t *value) {
    size_t length = value->size;
    while (length > 1 && value->data[length - 1] == '/') {
        --length;
    }
    if (length >= capacity) {
        length = capacity - 1;
    }
    if (length != 0) {
        memcpy(out, value->data, length);
    }
    out[length] = '\0';
}

// 旧快照永不释放：vfork 子进程与并发线程可能仍在读。
static void publish_snapshot_locked(void) {
    box_io_redirect_snapshot_t *snapshot =
            (box_io_redirect_snapshot_t *)calloc(1, sizeof(*snapshot));
    if (snapshot == NULL) {
        return;
    }
    snapshot->user_id = g_config_user_id < 0 ? 0 : g_config_user_id;
    snapshot->vpid = g_config_vpid;
    copy_trimmed(snapshot->internal_prefix, sizeof(snapshot->internal_prefix),
                 &g_config_internal);
    copy_trimmed(snapshot->external_prefix, sizeof(snapshot->external_prefix),
                 &g_config_external);
    copy_trimmed(snapshot->host_package, sizeof(snapshot->host_package), &g_config_host);
    atomic_store_explicit(&g_snapshot, snapshot, memory_order_release);
}

static const char *redirect_path(char *out, size_t out_size, const char *path,
                                 const box_io_redirect_snapshot_t *config) {
    if (path == NULL || out == NULL || out_size == 0 || config == NULL) {
        return NULL;
    }
    const char *absolute = path;
    char *resolved = NULL;
    if (path[0] != '/') {
        resolved = acquire_path_slot();
        if (!box_io_resolve_at_path_into(AT_FDCWD, path, resolved, PATH_MAX)) {
            return NULL;
        }
        box_util_normalize_path_in_place(resolved);
        absolute = resolved;
    } else if (box_util_path_has_parent_segment(path)) {
        const size_t length = strlen(path);
        if (length >= PATH_MAX) {
            return NULL;
        }
        resolved = acquire_path_slot();
        memcpy(resolved, path, length + 1);
        box_util_normalize_path_in_place(resolved);
        absolute = resolved;
    }

    if (box_io_map_guest_path(absolute, config, out, out_size)) {
        box_util_normalize_path_in_place(out);
        return out;
    }
    if (path[0] == '/') {
        return NULL;
    }
    return resolved;
}

static void assign_config(box_buf_t *target, const char *value) {
    box_buf_reset(target);
    if (value != NULL) {
        box_buf_append_cstr(target, value);
    }
}

static const char *apply_redirect_into_config(const char *path, char *out, size_t out_size,
                                              const box_io_redirect_snapshot_t *config) {
    const char *result = redirect_path(out, out_size, path, config);
    if (result == NULL || strcmp(result, path) == 0) {
        out[0] = '\0';
        return path;
    }
    const size_t length = strlen(result);
    if (length >= out_size) {
        out[0] = '\0';
        return path;
    }
    if (result != out) {
        memmove(out, result, length + 1);
    }
    return out;
}

void box_io_set_redirect_user_id(int user_id) {
    pthread_mutex_lock(&g_config_mutex);
    g_config_user_id = user_id < 0 ? 0 : user_id;
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_internal_directory_prefix(const char *prefix) {
    pthread_mutex_lock(&g_config_mutex);
    assign_config(&g_config_internal, prefix);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_external_directory_prefix(const char *prefix) {
    pthread_mutex_lock(&g_config_mutex);
    assign_config(&g_config_external, prefix);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_host_package_name(const char *package) {
    pthread_mutex_lock(&g_config_mutex);
    assign_config(&g_config_host, package);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_vpid(int vpid) {
    pthread_mutex_lock(&g_config_mutex);
    g_config_vpid = vpid;
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

const box_io_redirect_snapshot_t *box_io_redirect_snapshot(void) {
    return atomic_load_explicit(&g_snapshot, memory_order_acquire);
}

void box_io_refresh_redirect_snapshot(void) {
    pthread_mutex_lock(&g_config_mutex);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_configure_redirect(const box_io_redirect_config_t *config) {
    if (config == NULL) {
        return;
    }
    pthread_mutex_lock(&g_config_mutex);
    if (config->user_id >= 0) {
        g_config_user_id = config->user_id;
    }
    if (config->vpid >= 0) {
        g_config_vpid = config->vpid;
    }
    if (config->internal_prefix != NULL && config->internal_prefix[0] != '\0') {
        assign_config(&g_config_internal, config->internal_prefix);
    }
    if (config->external_prefix != NULL && config->external_prefix[0] != '\0') {
        assign_config(&g_config_external, config->external_prefix);
    }
    if (config->host_package != NULL && config->host_package[0] != '\0') {
        assign_config(&g_config_host, config->host_package);
    }
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

const char *box_io_apply_redirect(const char *path, box_buf_t *storage) {
    if (path == NULL || storage == NULL) {
        return path;
    }
    const int saved_errno = errno;
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config == NULL) {
        errno = saved_errno;
        return path;
    }
    const char *collapsed = collapse_duplicate_roots(path, config);
    if (collapsed != NULL) {
        return box_io_apply_redirect(collapsed, storage);
    }

    char *mapped = acquire_path_slot();
    const char *result = redirect_path(mapped, PATH_MAX, path, config);
    if (result == NULL || strcmp(result, path) == 0) {
        errno = saved_errno;
        return path;
    }
    box_buf_reset(storage);
    if (!box_buf_append_cstr(storage, result)) {
        errno = saved_errno;
        return path;
    }
    const char *text = box_buf_cstr(storage);
    if (text == NULL || text[0] == '\0') {
        errno = saved_errno;
        return path;
    }
    errno = saved_errno;
    return text;
}

const char *box_io_apply_redirect_into(const char *path, char *out, size_t out_size) {
    if (path == NULL || out == NULL || out_size == 0) {
        return path;
    }
    const int saved_errno = errno;
    out[0] = '\0';
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config != NULL) {
        const char *collapsed = collapse_duplicate_roots(path, config);
        if (collapsed != NULL) {
            const char *result = apply_redirect_into_config(collapsed, out, out_size, config);
            errno = saved_errno;
            return result;
        }
    }
    if (config == NULL || box_io_path_is_virtual_under(path, config)) {
        errno = saved_errno;
        return path;
    }

    const char *result = apply_redirect_into_config(path, out, out_size, config);
    errno = saved_errno;
    return result;
}

bool box_io_is_virtual_path(const char *path) {
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    return config != NULL && box_io_path_is_virtual_under(path, config);
}

const char *box_io_reverse_redirect_into(const char *path, char *out, size_t out_size) {
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config == NULL) {
        return NULL;
    }
    return box_io_reverse_map_path(path, config, out, out_size);
}

char *box_io_scratch_path_slot(void) {
    return acquire_path_slot();
}

const char *box_io_reverse_redirect_buf(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const int saved_errno = errno;
    const char *result = box_io_reverse_redirect_into(path, acquire_path_slot(), PATH_MAX);
    errno = saved_errno;
    return result;
}

const char *box_io_apply_redirect_buf(const char *path) {
    if (path == NULL) {
        return path;
    }
    const int saved_errno = errno;
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config != NULL) {
        const char *collapsed = collapse_duplicate_roots(path, config);
        if (collapsed != NULL) {
            char *slot = acquire_path_slot();
            const char *result = apply_redirect_into_config(collapsed, slot, PATH_MAX, config);
            errno = saved_errno;
            return result != NULL ? result : path;
        }
    }
    if (config == NULL || box_io_path_is_virtual_under(path, config)) {
        errno = saved_errno;
        return path;
    }
    char *slot = acquire_path_slot();
    const char *result = apply_redirect_into_config(path, slot, PATH_MAX, config);
    errno = saved_errno;
    return result;
}

box_io_at_path_view_t box_io_redirect_at_path_buf(int dirfd, const char *pathname) {
    box_io_at_path_view_t at = {dirfd, pathname, NULL};
    if (pathname == NULL) {
        return at;
    }
    const int saved_errno = errno;
    if (pathname[0] == '/') {
        const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
        if (config != NULL) {
            const char *collapsed = collapse_duplicate_roots(pathname, config);
            if (collapsed != NULL) {
                char *slot = acquire_path_slot();
                const char *mapped = box_io_apply_redirect_into(collapsed, slot, PATH_MAX);
                if (mapped != NULL) {
                    at.mapped = mapped;
                    at.dirfd = AT_FDCWD;
                }
                errno = saved_errno;
                return at;
            }
        }
        if (box_io_is_virtual_path(pathname)) {
            return at;
        }
        char *mapped = acquire_path_slot();
        if (box_io_apply_redirect_into(pathname, mapped, PATH_MAX) == mapped) {
            at.mapped = mapped;
            at.dirfd = AT_FDCWD;
        }
        errno = saved_errno;
        return at;
    }

    char *full = acquire_path_slot();
    if (!box_io_resolve_at_path_into(dirfd, pathname, full, PATH_MAX)) {
        errno = saved_errno;
        return at;
    }
    {
        const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
        if (config != NULL) {
            const char *collapsed = collapse_duplicate_roots(full, config);
            if (collapsed != NULL) {
                char *slot = acquire_path_slot();
                const char *mapped = box_io_apply_redirect_into(collapsed, slot, PATH_MAX);
                if (mapped != NULL) {
                    at.mapped = mapped;
                    at.dirfd = AT_FDCWD;
                }
                errno = saved_errno;
                return at;
            }
        }
    }
    if (box_io_is_virtual_path(full)) {
        errno = saved_errno;
        return at;
    }
    char *mapped = acquire_path_slot();
    if (box_io_apply_redirect_into(full, mapped, PATH_MAX) == mapped) {
        at.mapped = mapped;
        at.dirfd = AT_FDCWD;
    }
    errno = saved_errno;
    return at;
}

const char *box_io_at_path_view_path(const box_io_at_path_view_t *view) {
    if (view == NULL) {
        return NULL;
    }
    return view->mapped != NULL ? view->mapped : view->original;
}
