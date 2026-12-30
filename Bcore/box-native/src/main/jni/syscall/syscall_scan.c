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

#include "syscall.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include "../config/config.h"
#include "../log.h"
#include "BinarySyscallFinder.h"
#include "common/xdl-bridge.h"
#include "common/syscall_util.h"

#define BOX_SYSCALL_MAPS_LINE_SIZE (PATH_MAX + 128)
#define BOX_SYSCALL_DELETED_SUFFIX " (deleted)"
#define BOX_SYSCALL_DELETED_SUFFIX_LENGTH (sizeof(BOX_SYSCALL_DELETED_SUFFIX) - 1)

#define BOX_SYSCALL_SCAN_CHUNK (64u * 1024u)
#define BOX_SYSCALL_SCAN_LOOK_BEHIND 64u

#define BOX_SYSCALL_STAGING_WORDS \
    ((BOX_SYSCALL_SCAN_CHUNK + BOX_SYSCALL_SCAN_LOOK_BEHIND) / sizeof(uint32_t))

static bool perm_has(const char *perm, char flag) {
    return strchr(perm, flag) != NULL;
}
static bool perm_readable(const char *perm) {
    return perm_has(perm, 'r');
}
static bool perm_executable(const char *perm) {
    return perm_has(perm, 'x');
}

static bool ranges_overlap(uintptr_t a_start, uintptr_t a_end, uintptr_t b_start,
                           uintptr_t b_end) {
    return a_start < b_end && b_start < a_end;
}

void box_syscall_exec_range_list_clear(box_syscall_exec_range_list_t *list) {
    if (list == NULL) {
        return;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

bool box_syscall_exec_range_list_push(box_syscall_exec_range_list_t *list, uintptr_t start,
                                      uintptr_t end) {
    if (list == NULL) {
        return false;
    }
    if (list->count >= list->capacity) {
        const size_t next = list->capacity == 0 ? 8 : list->capacity * 2;
        if (next < list->capacity || next > SIZE_MAX / sizeof(box_syscall_exec_range_t)) {
            return false;
        }
        box_syscall_exec_range_t *items =
                (box_syscall_exec_range_t *)realloc(list->items, next * sizeof(*items));
        if (items == NULL) {
            return false;
        }
        list->items = items;
        list->capacity = next;
    }
    list->items[list->count].start = start;
    list->items[list->count].end = end;
    ++list->count;
    return true;
}

typedef struct box_syscall_str_list {
    char **items;
    size_t count;
    size_t capacity;
} box_syscall_str_list_t;

static void str_list_free(box_syscall_str_list_t *list) {
    if (list == NULL) {
        return;
    }
    for (size_t i = 0; i < list->count; ++i) {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static size_t str_list_index_of(const box_syscall_str_list_t *list, const char *text) {
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i], text) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

static bool str_list_push(box_syscall_str_list_t *list, const char *text) {
    if (list == NULL || text == NULL) {
        return false;
    }
    if (list->count >= list->capacity) {
        const size_t next = list->capacity == 0 ? 8 : list->capacity * 2;
        if (next < list->capacity || next > SIZE_MAX / sizeof(char *)) {
            return false;
        }
        char **items = (char **)realloc(list->items, next * sizeof(*items));
        if (items == NULL) {
            return false;
        }
        list->items = items;
        list->capacity = next;
    }
    char *copy = strdup(text);
    if (copy == NULL) {
        return false;
    }
    list->items[list->count++] = copy;
    return true;
}

static bool str_list_add_unique(box_syscall_str_list_t *list, const char *text) {
    if (str_list_index_of(list, text) != SIZE_MAX) {
        return false;
    }
    return str_list_push(list, text);
}

static void str_list_remove_at(box_syscall_str_list_t *list, size_t index) {
    if (list == NULL || index >= list->count) {
        return;
    }
    free(list->items[index]);
    if (index + 1 < list->count) {
        memmove(list->items + index, list->items + index + 1,
                (list->count - index - 1) * sizeof(char *));
    }
    --list->count;
}

static const char *skip_spaces(const char *cursor) {
    while (*cursor == ' ' || *cursor == '\t') {
        ++cursor;
    }
    return cursor;
}

static bool parse_hex_u64(const char **cursor, uint64_t *out) {
    const char *p = *cursor;
    uint64_t value = 0;
    int digits = 0;
    for (;;) {
        const char c = *p;
        unsigned d;
        if (c >= '0' && c <= '9') {
            d = (unsigned)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = (unsigned)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            d = (unsigned)(c - 'A' + 10);
        } else {
            break;
        }
        if (value > (UINT64_MAX >> 4)) {
            return false;
        }
        value = (value << 4) | d;
        ++p;
        ++digits;
    }
    if (digits == 0) {
        return false;
    }
    *cursor = p;
    *out = value;
    return true;
}

static bool parse_maps_line(const char *line, box_syscall_maps_entry_t *entry) {
    if (line == NULL || entry == NULL) {
        return false;
    }
    const char *p = line;
    uint64_t start = 0;
    uint64_t end = 0;
    uint64_t offset = 0;
    if (!parse_hex_u64(&p, &start) || *p != '-') {
        return false;
    }
    ++p;
    if (!parse_hex_u64(&p, &end) || end <= start) {
        return false;
    }
    if (*p != ' ' && *p != '\t') {
        return false;
    }
    p = skip_spaces(p);
    const char *perm_start = p;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        ++p;
    }
    const size_t perm_length = (size_t)(p - perm_start);
    if (perm_length == 0 || perm_length >= sizeof(entry->perm)) {
        return false;
    }
    memset(entry->perm, 0, sizeof(entry->perm));
    memcpy(entry->perm, perm_start, perm_length);
    p = skip_spaces(p);
    if (!parse_hex_u64(&p, &offset)) {
        return false;
    }
    p = skip_spaces(p);
    if (*p == '\0') {
        return false;
    }
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        ++p;
    }
    p = skip_spaces(p);
    if (*p < '0' || *p > '9') {
        return false;
    }
    while (*p >= '0' && *p <= '9') {
        ++p;
    }
    p = skip_spaces(p);

    size_t length = strcspn(p, "\r\n");
    if (length >= sizeof(entry->path)) {
        length = sizeof(entry->path) - 1;
    }
    memcpy(entry->path, p, length);
    entry->path[length] = '\0';
    entry->start = (uintptr_t)start;
    entry->end = (uintptr_t)end;
    entry->offset = offset;
    return true;
}

const char *box_syscall_strip_deleted_suffix(const char *path, char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return "";
    }
    const char *source = path != NULL ? path : "";
    const size_t length = strnlen(source, capacity - 1);
    memcpy(out, source, length);
    out[length] = '\0';
    if (length > BOX_SYSCALL_DELETED_SUFFIX_LENGTH &&
        strcmp(out + length - BOX_SYSCALL_DELETED_SUFFIX_LENGTH, BOX_SYSCALL_DELETED_SUFFIX) ==
                0) {
        out[length - BOX_SYSCALL_DELETED_SUFFIX_LENGTH] = '\0';
    }
    return out;
}

static bool is_injected_library_name(const char *name) {
    return box_config_is_self_library(name);
}

static bool is_framework_owned_directory(const char *path) {
    return box_config_is_owned_directory(path);
}

static _Atomic size_t g_page_size = 0;

static int scan_ranges(const char *source, const box_syscall_exec_range_list_t *ranges,
                       box_syscall_site_visitor_t visitor) {
    int total = 0;
    bool aborted = false;
    for (size_t i = 0; i < ranges->count; ++i) {
        total += box_syscall_scan_memory_range(source, ranges->items[i].start,
                                              ranges->items[i].end, visitor, &aborted, true);
        if (aborted) {
            break;
        }
    }
    return total;
}

typedef struct box_syscall_library_match {
    uintptr_t bias;
    const void *phdr;
    size_t phnum;
    bool found;
} box_syscall_library_match_t;

typedef struct box_syscall_library_query {
    const char *wanted;
    const char *wanted_name;
    box_syscall_library_match_t exact;
    box_syscall_library_match_t by_name;
    bool name_seen;
    bool name_ambiguous;
} box_syscall_library_query_t;

static int library_callback(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_syscall_library_query_t *query = (box_syscall_library_query_t *)data;
    if (info == NULL || info->dlpi_name == NULL || info->dlpi_name[0] == '\0') {
        return 0;
    }

    const char *name = info->dlpi_name;
    char stripped[PATH_MAX];
    if (strstr(name, BOX_SYSCALL_DELETED_SUFFIX) != NULL) {
        name = box_syscall_strip_deleted_suffix(name, stripped, sizeof(stripped));
    }

    if (strcmp(name, query->wanted) == 0) {
        query->exact.bias = (uintptr_t)info->dlpi_addr;
        query->exact.phdr = info->dlpi_phdr;
        query->exact.phnum = (size_t)info->dlpi_phnum;
        query->exact.found = true;
        return 1;
    }

    if (strcmp(box_syscall_basename_of(name), query->wanted_name) == 0) {
        if (query->name_seen) {
            query->name_ambiguous = true;
        } else {
            query->by_name.bias = (uintptr_t)info->dlpi_addr;
            query->by_name.phdr = info->dlpi_phdr;
            query->by_name.phnum = (size_t)info->dlpi_phnum;
            query->by_name.found = true;
            query->name_seen = true;
        }
    }
    return 0;
}

static bool find_library_match(const char *path, box_syscall_library_match_t *out,
                               bool report_ambiguity) {
    char wanted[PATH_MAX];
    box_syscall_strip_deleted_suffix(path, wanted, sizeof(wanted));
    if (wanted[0] == '\0') {
        return false;
    }

    box_syscall_library_query_t query;
    memset(&query, 0, sizeof(query));
    query.wanted = wanted;
    query.wanted_name = box_syscall_basename_of(wanted);
    box_xdl_iterate(library_callback, &query, XDL_FULL_PATHNAME);

    if (query.exact.found) {
        if (out != NULL) {
            *out = query.exact;
        }
        return true;
    }
    if (!query.by_name.found) {
        return false;
    }
    if (query.name_ambiguous && report_ambiguity) {
        LOGW("syscall scan: multiple loaded libraries named %s; using the first one", wanted);
    }
    if (out != NULL) {
        *out = query.by_name;
    }
    return true;
}

typedef struct box_syscall_resolve_path_context {
    uintptr_t address;
    char *out;
    size_t size;
} box_syscall_resolve_path_context_t;

static bool visit_containing_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_resolve_path_context_t *ctx = (box_syscall_resolve_path_context_t *)context;
    if (ctx->address < entry->start || ctx->address >= entry->end) {
        return true;
    }
    if (entry->offset != 0 || entry->path[0] == '\0') {
        return false;
    }
    box_syscall_strip_deleted_suffix(entry->path, ctx->out, ctx->size);
    return false;
}

typedef struct box_syscall_query_range_context {
    uintptr_t cursor;
    uintptr_t end;
    bool covered;
    bool all_executable;
    bool all_readable;
} box_syscall_query_range_context_t;

static bool visit_query_range_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_query_range_context_t *ctx = (box_syscall_query_range_context_t *)context;
    if (entry->end <= ctx->cursor) {
        return true;
    }
    if (entry->start > ctx->cursor) {
        ctx->covered = false;
        return false;
    }
    if (!perm_executable(entry->perm)) {
        ctx->all_executable = false;
    }
    if (!perm_readable(entry->perm)) {
        ctx->all_readable = false;
    }
    ctx->cursor = entry->end < ctx->end ? entry->end : ctx->end;
    return ctx->cursor < ctx->end;
}

typedef struct box_syscall_collect_maps_range_context {
    const char *wanted;
    box_syscall_exec_range_list_t *out;
} box_syscall_collect_maps_range_context_t;

static bool visit_collect_maps_range(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_collect_maps_range_context_t *ctx =
            (box_syscall_collect_maps_range_context_t *)context;
    if (entry->path[0] == '\0' || !perm_readable(entry->perm) || !perm_executable(entry->perm)) {
        return true;
    }
    const char *mapped = entry->path;
    char stripped[PATH_MAX];
    if (strstr(entry->path, BOX_SYSCALL_DELETED_SUFFIX) != NULL) {
        mapped = box_syscall_strip_deleted_suffix(entry->path, stripped, sizeof(stripped));
    }
    if (strcmp(mapped, ctx->wanted) != 0) {
        return true;
    }
    box_syscall_exec_range_list_push(ctx->out, entry->start, entry->end);
    return true;
}

typedef struct box_syscall_page_protection_context {
    uintptr_t page_base;
    uintptr_t page_end;
    bool found;
    bool patchable;
    int protection;
} box_syscall_page_protection_context_t;

static void fill_protection(box_syscall_page_protection_context_t *ctx, const char *perm) {
    ctx->protection = 0;
    if (perm_readable(perm)) {
        ctx->protection |= PROT_READ;
    }
    if (perm_has(perm, 'w')) {
        ctx->protection |= PROT_WRITE;
    }
    if (perm_executable(perm)) {
        ctx->protection |= PROT_EXEC;
    }
}

static bool visit_prepare_page(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_page_protection_context_t *ctx =
            (box_syscall_page_protection_context_t *)context;
    if (ctx->page_base < entry->start || ctx->page_base >= entry->end) {
        return true;
    }
    if (ctx->page_end > entry->end) {
        ctx->patchable = false;
        return false;
    }
    ctx->patchable = perm_readable(entry->perm) && perm_executable(entry->perm);
    fill_protection(ctx, entry->perm);
    return false;
}

static bool visit_single_page(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_page_protection_context_t *ctx =
            (box_syscall_page_protection_context_t *)context;
    if (ctx->page_base < entry->start || ctx->page_base >= entry->end) {
        return true;
    }
    if (ctx->page_end > entry->end) {
        return false;
    }
    ctx->found = true;
    fill_protection(ctx, entry->perm);
    return false;
}

typedef struct box_syscall_candidate_context {
    const char *requested_name;
    box_syscall_str_list_t *candidates;
} box_syscall_candidate_context_t;

static bool visit_candidate_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_candidate_context_t *ctx = (box_syscall_candidate_context_t *)context;
    if (entry->path[0] == '\0' || !box_syscall_is_app_so_path(entry->path)) {
        return true;
    }

    char mapped[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, mapped, sizeof(mapped));
    if (strcmp(box_syscall_basename_of(mapped), ctx->requested_name) != 0) {
        return true;
    }

    str_list_add_unique(ctx->candidates, mapped);
    return true;
}

typedef struct box_syscall_java_process_context {
    bool found;
} box_syscall_java_process_context_t;

static bool visit_java_process_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_java_process_context_t *ctx = (box_syscall_java_process_context_t *)context;
    if (entry->path[0] == '\0') {
        return true;
    }
    if (strstr(entry->path, "/libart.so") != NULL ||
        strstr(entry->path, "/libandroid_runtime.so") != NULL) {
        ctx->found = true;
        return false;
    }
    return true;
}

typedef struct box_syscall_library_collect_context {
    box_syscall_str_list_t *libraries;
} box_syscall_library_collect_context_t;

static bool visit_library_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_library_collect_context_t *ctx =
            (box_syscall_library_collect_context_t *)context;
    if (entry->path[0] != '\0' && box_syscall_is_app_so_path(entry->path)) {
        char stripped[PATH_MAX];
        box_syscall_strip_deleted_suffix(entry->path, stripped, sizeof(stripped));
        str_list_add_unique(ctx->libraries, stripped);
    }
    return true;
}

static bool read_self_exe(char *out, size_t size) {
    if (out == NULL || size == 0) {
        return false;
    }
    const ssize_t length = readlink("/proc/self/exe", out, size - 1);
    if (length <= 0) {
        out[0] = '\0';
        return false;
    }
    out[length] = '\0';
    return true;
}

typedef struct box_syscall_maps_line_buffer {
    char *data;
    size_t capacity;
    size_t length;
    bool truncated;
} box_syscall_maps_line_buffer_t;

static void maps_line_buffer_append(box_syscall_maps_line_buffer_t *buffer, const char *chunk,
                                    size_t size) {
    if (buffer->truncated || size == 0) {
        return;
    }
    const size_t room = buffer->capacity - 1 - buffer->length;
    if (size > room) {
        memcpy(buffer->data + buffer->length, chunk, room);
        buffer->length += room;
        buffer->truncated = true;
        return;
    }
    memcpy(buffer->data + buffer->length, chunk, size);
    buffer->length += size;
}

static bool maps_line_buffer_flush(box_syscall_maps_line_buffer_t *buffer,
                                   box_syscall_maps_visitor_t visit, void *context) {
    bool want_more = true;
    if (!buffer->truncated && buffer->length > 0) {
        buffer->data[buffer->length] = '\0';
        box_syscall_maps_entry_t entry;
        memset(&entry, 0, sizeof(entry));
        if (parse_maps_line(buffer->data, &entry)) {
            want_more = visit(&entry, context);
        }
    }
    buffer->length = 0;
    buffer->truncated = false;
    return want_more;
}

typedef struct box_syscall_scan_context {
    box_syscall_site_visitor_t visitor;
    int count;
    bool aborted;
} box_syscall_scan_context_t;

static bool scan_callback(const char *path, int syscall_number, void *site, void *userdata) {
    box_syscall_scan_context_t *context = (box_syscall_scan_context_t *)userdata;
    if (context->count < INT_MAX) {
        ++context->count;
    }
    if (context->visitor != NULL && !context->visitor(path, syscall_number, site)) {
        context->aborted = true;
        return false;
    }
    return true;
}

static pthread_mutex_t g_scanned_mutex = PTHREAD_MUTEX_INITIALIZER;
static box_syscall_str_list_t g_scanned_files;

static bool claim_scan_target(const char *path) {
    pthread_mutex_lock(&g_scanned_mutex);
    const bool inserted = str_list_add_unique(&g_scanned_files, path);
    pthread_mutex_unlock(&g_scanned_mutex);
    return inserted;
}

static void release_scan_target(const char *path) {
    pthread_mutex_lock(&g_scanned_mutex);
    const size_t index = str_list_index_of(&g_scanned_files, path);
    if (index != SIZE_MAX) {
        str_list_remove_at(&g_scanned_files, index);
    }
    pthread_mutex_unlock(&g_scanned_mutex);
}

static int scan_library_exec_ranges(const char *path, box_syscall_site_visitor_t visitor,
                                    bool *found) {
    if (found != NULL) {
        *found = false;
    }
    if (visitor == NULL) {
        return 0;
    }

    box_syscall_exec_range_list_t ranges = BOX_SYSCALL_EXEC_RANGE_LIST_INIT;
    if (!box_syscall_collect_loaded_library_ranges(path, &ranges)) {
        LOGW("syscall scan: %s: no readable executable range resolved "
             "(not linker-visible and no r+x mapping in /proc/self/maps)",
             path);
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }
    if (found != NULL) {
        *found = true;
    }
    const int scanned = scan_ranges(path, &ranges, visitor);
    box_syscall_exec_range_list_clear(&ranges);
    return scanned;
}

static pthread_mutex_t g_patch_mutex = PTHREAD_MUTEX_INITIALIZER;

pthread_mutex_t *box_syscall_patch_mutex(void) {
    return &g_patch_mutex;
}

void box_syscall_patch_guard_enter(box_syscall_patch_guard_t *guard) {
    if (guard == NULL) {
        return;
    }
    guard->mutex = box_syscall_patch_mutex();
    pthread_mutex_lock(guard->mutex);
}

void box_syscall_patch_guard_leave(box_syscall_patch_guard_t *guard) {
    if (guard == NULL || guard->mutex == NULL) {
        return;
    }
    pthread_mutex_unlock(guard->mutex);
    guard->mutex = NULL;
}

bool box_syscall_for_each_maps_entry(box_syscall_maps_visitor_t visit, void *context) {
    if (visit == NULL) {
        return false;
    }

    const int fd =
            (int)syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        LOGE("syscall scan: unable to open /proc/self/maps: errno=%d", errno);
        return false;
    }

    static _Thread_local char line[BOX_SYSCALL_MAPS_LINE_SIZE];
    box_syscall_maps_line_buffer_t buffer;
    buffer.data = line;
    buffer.capacity = sizeof(line);
    buffer.length = 0;
    buffer.truncated = false;

    bool keep_going = true;
    bool read_failed = false;

    char chunk[4096];
    while (keep_going) {
        const long got = syscall(SYS_read, fd, chunk, sizeof(chunk));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            read_failed = true;
            break;
        }
        if (got == 0) {
            break;
        }

        const char *cursor = chunk;
        const char *const end = chunk + got;
        while (keep_going) {
            const char *newline =
                    (const char *)memchr(cursor, '\n', (size_t)(end - cursor));
            if (newline == NULL) {
                maps_line_buffer_append(&buffer, cursor, (size_t)(end - cursor));
                break;
            }
            maps_line_buffer_append(&buffer, cursor, (size_t)(newline - cursor));
            keep_going = maps_line_buffer_flush(&buffer, visit, context);
            cursor = newline + 1;
        }
    }

    if (keep_going && buffer.length > 0) {
        maps_line_buffer_flush(&buffer, visit, context);
    }

    sys_close(fd);

    if (read_failed) {
        LOGE("syscall scan: unable to read /proc/self/maps: errno=%d", errno);
        return false;
    }
    return true;
}

const char *box_syscall_basename_of(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const char *name = strrchr(path, '/');
    return name == NULL ? path : name + 1;
}

bool box_syscall_path_has_shared_object_suffix(const char *path) {
    if (path == NULL) {
        return false;
    }
    const char *base = box_syscall_basename_of(path);
    const char *cursor = base;
    while ((cursor = strstr(cursor, ".so")) != NULL) {
        const char *tail = cursor + 3;
        if (*tail == '\0') {
            return true;
        }
        if (*tail == '.') {
            bool ok = true;
            for (const char *digit = tail + 1; *digit != '\0'; ++digit) {
                if ((*digit < '0' || *digit > '9') && *digit != '.') {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                return true;
            }
        }
        ++cursor;
    }
    return false;
}

typedef struct box_syscall_path_prefix {
    const char *text;
    size_t length;
} box_syscall_path_prefix_t;

#define BOX_SYSCALL_PREFIX(value) {value, sizeof(value) - 1}

static const box_syscall_path_prefix_t g_system_prefixes[] = {
    BOX_SYSCALL_PREFIX("/apex/"),
    BOX_SYSCALL_PREFIX("/system/"),
    BOX_SYSCALL_PREFIX("/system_ext/"),
    BOX_SYSCALL_PREFIX("/vendor/"),
    BOX_SYSCALL_PREFIX("/product/"),
    BOX_SYSCALL_PREFIX("/odm/"),
    BOX_SYSCALL_PREFIX("/oem/"),
    BOX_SYSCALL_PREFIX("/bionic/"),
    BOX_SYSCALL_PREFIX("/data/asan/"),
    BOX_SYSCALL_PREFIX("/data/nativetest/"),
    BOX_SYSCALL_PREFIX("/data/nativetest64/"),
    BOX_SYSCALL_PREFIX("/data/local/tmp/"),
    BOX_SYSCALL_PREFIX("/sbin/"),
    BOX_SYSCALL_PREFIX("/bin/"),
    BOX_SYSCALL_PREFIX("/lib/"),
    BOX_SYSCALL_PREFIX("/lib64/"),
    BOX_SYSCALL_PREFIX("/usr/lib/"),
    BOX_SYSCALL_PREFIX("/usr/lib64/"),
};

bool box_syscall_is_system_library_path(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }
    for (size_t i = 0; i < sizeof(g_system_prefixes) / sizeof(g_system_prefixes[0]); ++i) {
        const box_syscall_path_prefix_t *prefix = &g_system_prefixes[i];
        if (strncmp(path, prefix->text, prefix->length) == 0) {
            return true;
        }
    }
    return false;
}

bool box_syscall_is_app_so_path(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }

    static _Thread_local char normalized[PATH_MAX];
    box_syscall_strip_deleted_suffix(path, normalized, sizeof(normalized));
    if (normalized[0] == '\0') {
        return false;
    }
    if (!box_syscall_path_has_shared_object_suffix(normalized)) {
        return false;
    }
    if (box_syscall_is_system_library_path(normalized)) {
        return false;
    }
    if (is_framework_owned_directory(normalized)) {
        return false;
    }
    if (is_injected_library_name(box_syscall_basename_of(normalized))) {
        return false;
    }
    return true;
}

bool box_syscall_is_worth_scanning(const char *requested_path) {
    if (requested_path == NULL || requested_path[0] == '\0') {
        return false;
    }

    const char *name = box_syscall_basename_of(requested_path);
    if (name == NULL || name[0] == '\0' ||
        !box_syscall_path_has_shared_object_suffix(name)) {
        return false;
    }
    if (is_injected_library_name(name)) {
        return false;
    }
    if (requested_path[0] != '/') {
        return true;
    }

    static _Thread_local char normalized[PATH_MAX];
    box_syscall_strip_deleted_suffix(requested_path, normalized, sizeof(normalized));
    if (box_syscall_is_system_library_path(normalized) ||
        is_framework_owned_directory(normalized)) {
        return false;
    }
    return true;
}

bool box_syscall_query_memory_range(uintptr_t address, size_t length,
                                    box_syscall_memory_range_state_t *state) {
    if (state == NULL || length == 0 || address == 0) {
        return false;
    }

    const uintptr_t end = address + length;
    if (end <= address) {
        return false;
    }

    box_syscall_query_range_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.covered = true;
    ctx.all_executable = true;
    ctx.all_readable = true;
    ctx.cursor = address;
    ctx.end = end;

    if (!box_syscall_for_each_maps_entry(visit_query_range_entry, &ctx)) {
        return false;
    }

    memset(state, 0, sizeof(*state));
    state->fully_mapped = ctx.covered && ctx.cursor >= end;
    state->all_executable = state->fully_mapped && ctx.all_executable;
    state->all_readable = state->fully_mapped && ctx.all_readable;
    return true;
}

bool box_syscall_collect_exec_maps_ranges(const char *file_path,
                                         box_syscall_exec_range_list_t *out) {
    if (out == NULL) {
        return false;
    }

    char wanted[PATH_MAX];
    box_syscall_strip_deleted_suffix(file_path, wanted, sizeof(wanted));
    if (wanted[0] == '\0') {
        return true;
    }

    box_syscall_collect_maps_range_context_t ctx;
    ctx.wanted = wanted;
    ctx.out = out;
    return box_syscall_for_each_maps_entry(visit_collect_maps_range, &ctx);
}

void box_syscall_collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                        const void *phdr, size_t phnum,
                                        box_syscall_exec_range_list_t *out) {
    if (out == NULL || phdr == NULL || phnum == 0) {
        return;
    }

    if (path == NULL || path[0] != '/') {
        return;
    }

    box_syscall_exec_range_list_t maps_ranges = BOX_SYSCALL_EXEC_RANGE_LIST_INIT;
    if (!box_syscall_collect_exec_maps_ranges(path, &maps_ranges)) {
        LOGW("syscall scan: /proc/self/maps unavailable; skip scanning %s", path);
        box_syscall_exec_range_list_clear(&maps_ranges);
        return;
    }
    if (maps_ranges.count == 0) {
        box_syscall_exec_range_list_clear(&maps_ranges);
        return;
    }

    const ElfW(Phdr) *headers = (const ElfW(Phdr) *)phdr;
    for (size_t i = 0; i < phnum; ++i) {
        const ElfW(Phdr) *p = &headers[i];
        if (p->p_type != PT_LOAD || (p->p_flags & PF_X) == 0 || p->p_memsz == 0) {
            continue;
        }

        const uint64_t vaddr = (uint64_t)p->p_vaddr;
        const uint64_t memsz = (uint64_t)p->p_memsz;
        if (vaddr > UINTPTR_MAX - load_bias) {
            LOGW("syscall scan: %s has a wrapped PT_LOAD segment; skip", path);
            continue;
        }
        const uintptr_t elf_start = load_bias + (uintptr_t)vaddr;
        if (memsz > UINTPTR_MAX - elf_start) {
            LOGW("syscall scan: %s has a wrapped PT_LOAD segment; skip", path);
            continue;
        }
        const uintptr_t elf_end = elf_start + (uintptr_t)memsz;
        for (size_t m = 0; m < maps_ranges.count; ++m) {
            const box_syscall_exec_range_t *mapping = &maps_ranges.items[m];
            if (!ranges_overlap(elf_start, elf_end, mapping->start, mapping->end)) {
                continue;
            }
            const uintptr_t start =
                    elf_start > mapping->start ? elf_start : mapping->start;
            const uintptr_t end = elf_end < mapping->end ? elf_end : mapping->end;
            if (start < end) {
                box_syscall_exec_range_list_push(out, start, end);
            }
        }
    }

    box_syscall_exec_range_list_clear(&maps_ranges);
}

bool box_syscall_collect_loaded_library_ranges(const char *path,
                                              box_syscall_exec_range_list_t *out) {
    if (out == NULL) {
        return false;
    }
    box_syscall_exec_range_list_clear(out);

    char wanted[PATH_MAX];
    box_syscall_strip_deleted_suffix(path, wanted, sizeof(wanted));
    if (wanted[0] == '\0') {
        return false;
    }

    box_syscall_library_match_t match;
    memset(&match, 0, sizeof(match));
    if (find_library_match(path, &match, true)) {
        box_syscall_collect_exec_elf_ranges(wanted, match.bias, match.phdr, match.phnum, out);
    }

    if (out->count == 0) {
        if (!box_syscall_collect_exec_maps_ranges(wanted, out)) {
            return false;
        }
    }
    return out->count != 0;
}

bool box_syscall_is_library_linked(const char *path) {
    return find_library_match(path, NULL, false);
}

bool box_syscall_collect_main_executable_ranges(char *path_out, size_t path_capacity,
                                               box_syscall_exec_range_list_t *out) {
    if (out == NULL) {
        return false;
    }

    void *phdr = NULL;
    size_t phnum = 0;
    uintptr_t bias = 0;
    if (!box_xdl_main_executable(&phdr, &phnum, &bias)) {
        LOGW("syscall scan: main executable is not in dl_iterate_phdr");
        return false;
    }

    char executable[PATH_MAX] = {0};
    if (bias != 0) {
        box_syscall_resolve_path_context_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.address = bias;
        ctx.out = executable;
        ctx.size = sizeof(executable);
        box_syscall_for_each_maps_entry(visit_containing_entry, &ctx);
    }
    if (executable[0] == '\0') {
        read_self_exe(executable, sizeof(executable));
    }

    if (executable[0] == '\0' || box_syscall_is_system_library_path(executable)) {
        return false;
    }

    box_syscall_collect_exec_elf_ranges(executable, bias, phdr, phnum, out);
    if (path_out != NULL && path_capacity > 0) {
        const size_t length = strnlen(executable, path_capacity - 1);
        memcpy(path_out, executable, length);
        path_out[length] = '\0';
    }
    return true;
}

size_t box_syscall_read_self_memory(uintptr_t address, void *out, size_t size) {
    if (out == NULL || size == 0 || address == 0) {
        return 0;
    }

    struct iovec local;
    struct iovec remote;
    local.iov_base = out;
    local.iov_len = size;
    remote.iov_base = (void *)address;
    remote.iov_len = size;

    const long copied =
            syscall(__NR_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    if (copied <= 0) {
        return 0;
    }
    return (size_t)copied > size ? size : (size_t)copied;
}

size_t box_syscall_page_size_bytes(void) {
    size_t page = atomic_load_explicit(&g_page_size, memory_order_relaxed);
    if (page != 0) {
        return page;
    }
    const long value = sysconf(_SC_PAGESIZE);
    page = value > 0 ? (size_t)value : 4096u;
    atomic_store_explicit(&g_page_size, page, memory_order_relaxed);
    return page;
}

bool box_syscall_is_syscall_instruction(uintptr_t address) {
    uint32_t insn = 0;
    return box_syscall_read_self_memory(address, &insn, sizeof(insn)) == sizeof(insn) &&
           insn == 0xD4000001u;
}

bool box_syscall_prepare_code_page_for_patch(uintptr_t address) {
    const size_t page = box_syscall_page_size_bytes();
    if (page == 0 || (page & (page - 1)) != 0) {
        return false;
    }
    const uintptr_t page_base = address & ~(uintptr_t)(page - 1);
    const uintptr_t page_end = page_base + page;
    if (page_end <= page_base) {
        return false;
    }

    box_syscall_page_protection_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.page_base = page_base;
    ctx.page_end = page_end;
    box_syscall_for_each_maps_entry(visit_prepare_page, &ctx);
    if (!ctx.patchable || ctx.protection == 0) {
        return false;
    }

    if (syscall(__NR_mprotect, page_base, page, ctx.protection | PROT_WRITE) != 0) {
        return false;
    }
    if (syscall(__NR_mprotect, page_base, page, ctx.protection) != 0) {
        LOGE("syscall scan: failed to restore protection at %p: errno=%d", (void *)page_base,
             errno);
        return false;
    }
    return true;
}

size_t box_syscall_capture_code_pages(uintptr_t address, size_t length,
                                     box_syscall_code_page_protection_t *out, size_t capacity) {
    if (address == 0 || length == 0 || out == NULL || capacity == 0) {
        return 0;
    }

    const size_t page = box_syscall_page_size_bytes();
    if (page == 0 || (page & (page - 1)) != 0) {
        return 0;
    }

    const uintptr_t first_page = address & ~(uintptr_t)(page - 1);
    const uintptr_t last_offset = length - 1;
    if (address > UINTPTR_MAX - last_offset) {
        return 0;
    }
    const uintptr_t last_page = (address + last_offset) & ~(uintptr_t)(page - 1);

    size_t captured = 0;
    for (uintptr_t current = first_page; captured < capacity; current += page) {
        box_syscall_page_protection_context_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.page_base = current;
        ctx.page_end = current + page;
        box_syscall_for_each_maps_entry(visit_single_page, &ctx);
        if (ctx.found && ctx.protection != 0) {
            out[captured].page = current;
            out[captured].protection = ctx.protection;
            ++captured;
        }
        if (current >= last_page || page > UINTPTR_MAX - current) {
            break;
        }
    }
    return captured;
}

void box_syscall_restore_code_pages(const box_syscall_code_page_protection_t *pages,
                                   size_t count) {
    if (pages == NULL) {
        return;
    }
    const size_t page = box_syscall_page_size_bytes();
    for (size_t i = 0; i < count; ++i) {
        if ((pages[i].protection & PROT_WRITE) == 0) {
            continue;
        }
        if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0) {
            LOGE("syscall scan: failed to restore write permission at %p: errno=%d",
                 (void *)pages[i].page, errno);
        }
    }
}

void box_syscall_restore_code_pages_strict(const box_syscall_code_page_protection_t *pages,
                                          size_t count) {
    if (pages == NULL) {
        return;
    }
    const size_t page = box_syscall_page_size_bytes();
    for (size_t i = 0; i < count; ++i) {
        if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0) {
            LOGE("syscall scan: failed to restore protection at %p: errno=%d",
                 (void *)pages[i].page, errno);
        }
    }
}

int box_syscall_scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                                  box_syscall_site_visitor_t visitor, bool *aborted,
                                  bool require_executable) {
    if (aborted != NULL) {
        *aborted = false;
    }
    if (start >= end || visitor == NULL) {
        return 0;
    }

    const char *origin = source != NULL ? source : "?";

    box_syscall_memory_range_state_t state;
    memset(&state, 0, sizeof(state));
    if (!box_syscall_query_memory_range(start, end - start, &state) || !state.fully_mapped ||
        !state.all_readable || (require_executable && !state.all_executable)) {
        LOGW("syscall scan: skip [%p, %p) from %s (mapped=%d readable=%d executable=%d)",
             (void *)start, (void *)end, origin, (int)state.fully_mapped,
             (int)state.all_readable, (int)state.all_executable);
        return 0;
    }

    uintptr_t cursor = start;
    if ((cursor & 3u) != 0) {
        if (cursor > UINTPTR_MAX - 3u) {
            return 0;
        }
        cursor = (cursor + 3u) & ~(uintptr_t)3u;
    }
    if (cursor >= end) {
        return 0;
    }

    static _Thread_local uint32_t *staging = NULL;
    if (staging == NULL) {
        staging = (uint32_t *)malloc(BOX_SYSCALL_STAGING_WORDS * sizeof(uint32_t));
        if (staging == NULL) {
            return 0;
        }
    }

    box_syscall_scan_context_t context;
    context.visitor = visitor;
    context.count = 0;
    context.aborted = false;

    while (cursor < end) {
        const uintptr_t behind = (cursor - start >= BOX_SYSCALL_SCAN_LOOK_BEHIND)
                                         ? cursor - BOX_SYSCALL_SCAN_LOOK_BEHIND
                                         : cursor;
        const uintptr_t hi = (end - cursor <= BOX_SYSCALL_SCAN_CHUNK) ? end
                                                                     : cursor + BOX_SYSCALL_SCAN_CHUNK;
        const size_t want = (size_t)(hi - behind);

        const size_t copied = box_syscall_read_self_memory(behind, staging, want);
        if (copied >= sizeof(uint32_t)) {
            const uintptr_t readable_end = behind + copied;
            const uintptr_t scan_end = hi < readable_end ? hi : readable_end;
            const size_t first = (size_t)((cursor - behind) / sizeof(uint32_t));
            const size_t limit = (size_t)((scan_end - behind) / sizeof(uint32_t));
            if (limit > first) {
                box_syscall_code_buffer_t buffer;
                buffer.insns = staging;
                buffer.count = copied / sizeof(uint32_t);
                buffer.base = behind;
                box_syscall_search_buffer(&buffer, first, limit, origin, scan_callback, &context);
                if (context.aborted) {
                    break;
                }
            }
        }
        cursor = hi;
    }

    if (aborted != NULL) {
        *aborted = context.aborted;
    }
    return context.count;
}

int box_syscall_scan_exec_ranges(const char *source,
                                 const box_syscall_exec_range_list_t *ranges,
                                 box_syscall_site_visitor_t visitor) {
    if (visitor == NULL || ranges == NULL) {
        return 0;
    }
    return scan_ranges(source, ranges, visitor);
}

int box_syscall_scan_loaded_library(const char *requested_path,
                                   box_syscall_site_visitor_t visitor) {
    if (visitor == NULL || !box_syscall_is_worth_scanning(requested_path)) {
        return 0;
    }

    const char *requested_name = box_syscall_basename_of(requested_path);
    if (requested_name == NULL || requested_name[0] == '\0') {
        return 0;
    }

    box_syscall_str_list_t candidates = {NULL, 0, 0};
    box_syscall_candidate_context_t ctx;
    ctx.requested_name = requested_name;
    ctx.candidates = &candidates;
    box_syscall_for_each_maps_entry(visit_candidate_entry, &ctx);

    if (candidates.count == 0 && requested_path[0] == '/' &&
        box_syscall_is_app_so_path(requested_path)) {
        char stripped[PATH_MAX];
        box_syscall_strip_deleted_suffix(requested_path, stripped, sizeof(stripped));
        str_list_push(&candidates, stripped);
    }

    if (candidates.count == 0) {
        LOGW("syscall scan: request %s: no matching application SO in /proc/self/maps "
             "(basename mismatch, already unloaded, or filtered as a system/framework path)",
             requested_path);
        str_list_free(&candidates);
        return 0;
    }

    int scanned = 0;
    for (size_t i = 0; i < candidates.count; ++i) {
        const char *path = candidates.items[i];
        if (!claim_scan_target(path)) {
            continue;
        }

        bool found = false;
        scan_library_exec_ranges(path, visitor, &found);
        if (!found) {
            release_scan_target(path);
            continue;
        }
        ++scanned;
    }
    str_list_free(&candidates);
    return scanned;
}

int box_syscall_scan_main_executable(box_syscall_site_visitor_t visitor) {
    if (visitor == NULL) {
        return 0;
    }

    char path[PATH_MAX] = {0};
    box_syscall_exec_range_list_t ranges = BOX_SYSCALL_EXEC_RANGE_LIST_INIT;
    if (!box_syscall_collect_main_executable_ranges(path, sizeof(path), &ranges)) {
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }

    const int scanned = scan_ranges(path, &ranges, visitor);
    box_syscall_exec_range_list_clear(&ranges);
    return scanned;
}

bool box_syscall_is_android_java_process(void) {
    box_syscall_java_process_context_t ctx;
    ctx.found = false;
    box_syscall_for_each_maps_entry(visit_java_process_entry, &ctx);
    return ctx.found;
}

int box_syscall_record_virtual_application_libraries(box_syscall_site_visitor_t visitor) {
    if (visitor == NULL) {
        return 0;
    }

    box_syscall_str_list_t libraries = {NULL, 0, 0};
    box_syscall_library_collect_context_t ctx;
    ctx.libraries = &libraries;
    box_syscall_for_each_maps_entry(visit_library_entry, &ctx);

    int scanned = 0;
    for (size_t i = 0; i < libraries.count; ++i) {
        const char *path = libraries.items[i];
        if (!box_syscall_is_library_linked(path)) {
            continue;
        }
        scanned += box_syscall_scan_loaded_library(path, visitor);
    }
    str_list_free(&libraries);
    return scanned;
}
