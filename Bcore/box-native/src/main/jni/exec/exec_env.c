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
#include <string.h>
#include <sys/stat.h>

#include "common/syscall_util.h"
#include "common/util.h"
#include "exec/exec.h"
#include "io/io.h"
#include "vm_vpid.h"

#define BOX_EXEC_MAX_ENV 512
#define BOX_EXEC_ENV_CAPACITY (BOX_EXEC_MAX_ENV - 1)
#define BOX_EXEC_LIBRARY_PATH_CAPACITY 8192
#define BOX_EXEC_PRELOAD_CAPACITY 4096
#define BOX_EXEC_INJECTED_ENV_ENTRIES 4

/* vfork-safe: all large scratch lives in .bss, never on the stack or heap. */
typedef struct box_exec_env_scratch {
    char *final_env[BOX_EXEC_MAX_ENV];
    char ld_library_path[BOX_EXEC_LIBRARY_PATH_CAPACITY];
    char ld_preload[BOX_EXEC_PRELOAD_CAPACITY];
    char runpath[4096];
    char item[PATH_MAX];
    char mapped_item[PATH_MAX];
    char directory[PATH_MAX];
    char lib_directory[PATH_MAX];
    char mapped_library_path[BOX_EXEC_LIBRARY_PATH_CAPACITY];
    char mapped_preload[BOX_EXEC_PRELOAD_CAPACITY];
    char merged_preload[BOX_EXEC_PRELOAD_CAPACITY];
    char ld_library_entry[BOX_EXEC_LIBRARY_PATH_CAPACITY + 32];
    char ld_preload_entry[BOX_EXEC_PRELOAD_CAPACITY + 32];
    char box_vpid_entry[64];
    char list_item[PATH_MAX];
    char list_mapped[PATH_MAX];
} box_exec_env_scratch_t;

static box_exec_env_scratch_t g_env_scratch;

static bool entry_name_is(const char *entry, size_t name_length, const char *name,
                          size_t name_size) {
    return name_length == name_size && memcmp(entry, name, name_size) == 0;
}

#define BOX_EXEC_ENV_IS(entry, name_length, literal) \
    entry_name_is((entry), (name_length), (literal), sizeof(literal) - 1)

static bool is_blank(char value) {
    return value == ':' || value == ' ' || value == '\t' || value == '\n' || value == '\r';
}

static bool preload_list_has(const char *list, const char *entry) {
    if (list == NULL || entry == NULL || entry[0] == '\0') {
        return false;
    }
    const size_t entry_length = strlen(entry);
    const char *cursor = list;
    while (*cursor != '\0') {
        while (is_blank(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_blank(*cursor)) {
            ++cursor;
        }
        const size_t length = (size_t)(cursor - start);
        if (length == entry_length && memcmp(start, entry, length) == 0) {
            return true;
        }
    }
    return false;
}

typedef struct box_exec_colon_list {
    char *buffer;
    size_t capacity;
    size_t length;
    bool ok;
} box_exec_colon_list_t;

static void colon_list_init(box_exec_colon_list_t *list, char *target, size_t size) {
    list->buffer = target;
    list->capacity = size;
    list->length = 0;
    list->ok = true;
    if (target != NULL && size > 0) {
        target[0] = '\0';
    } else {
        list->ok = false;
    }
}

static bool colon_list_contains(const box_exec_colon_list_t *list, const char *item,
                                size_t count) {
    if (list->buffer == NULL) {
        return false;
    }
    size_t start = 0;
    while (start < list->length) {
        size_t end = start;
        while (end < list->length && list->buffer[end] != ':') {
            ++end;
        }
        if (end - start == count && memcmp(list->buffer + start, item, count) == 0) {
            return true;
        }
        start = end + 1;
    }
    return false;
}

static bool colon_list_add_span(box_exec_colon_list_t *list, const char *item, size_t count) {
    if (!list->ok) {
        return false;
    }
    if (count == 0 || colon_list_contains(list, item, count)) {
        return true;
    }
    const size_t extra = (list->length != 0 ? 1 : 0) + count;
    if (list->length + extra + 1 > list->capacity) {
        list->ok = false;
        return false;
    }
    if (list->length != 0) {
        list->buffer[list->length++] = ':';
    }
    memcpy(list->buffer + list->length, item, count);
    list->length += count;
    list->buffer[list->length] = '\0';
    return true;
}

static bool colon_list_add(box_exec_colon_list_t *list, const char *item) {
    return item != NULL && colon_list_add_span(list, item, strlen(item));
}

static bool map_path_list_into(const char *value, char separator, char *out, size_t capacity,
                               const box_exec_shim_paths_t *shim) {
    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, out, capacity);
    size_t start = 0;
    bool changed = false;
    while (true) {
        const char *cursor = value + start;
        const char *end = strchr(cursor, separator);
        const size_t length = (end != NULL) ? (size_t)(end - cursor) : strlen(cursor);

        if (length >= PATH_MAX) {
            return false;
        }
        char *item = g_env_scratch.list_item;
        memcpy(item, cursor, length);
        item[length] = '\0';

        const char *mapped = item;
        if (length != 0 && !(shim != NULL && box_exec_is_shim_directory_path(item, shim))) {
            mapped = box_io_apply_redirect_into(item, g_env_scratch.list_mapped, PATH_MAX);
            if (mapped != item) {
                changed = true;
            }
        }
        box_fixed_buffer_append(&writer, mapped);

        if (end == NULL) {
            break;
        }
        box_fixed_buffer_append_char(&writer, separator);
        start += length + 1;
    }
    return writer.ok && changed;
}

static bool map_preload_list_into(const char *value, char *out, size_t capacity,
                                  const box_exec_shim_paths_t *shim) {
    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, out, capacity);
    bool changed = false;
    bool first = true;
    const char *cursor = value;
    while (*cursor != '\0') {
        while (is_blank(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_blank(*cursor)) {
            ++cursor;
        }
        const size_t length = (size_t)(cursor - start);
        if (length == 0) {
            continue;
        }
        if (length >= PATH_MAX) {
            return false;
        }

        char *item = g_env_scratch.list_item;
        memcpy(item, start, length);
        item[length] = '\0';

        const char *mapped = item;
        if (!(shim != NULL && box_exec_is_shim_directory_path(item, shim))) {
            mapped = box_io_apply_redirect_into(item, g_env_scratch.list_mapped, PATH_MAX);
            if (mapped != item) {
                changed = true;
            }
        }
        if (!first) {
            box_fixed_buffer_append_char(&writer, ' ');
        }
        box_fixed_buffer_append(&writer, mapped);
        first = false;
    }
    return writer.ok && changed;
}

static void append_colon_items(box_exec_colon_list_t *list, const char *value) {
    if (value == NULL) {
        return;
    }
    const char *cursor = value;
    while (*cursor != '\0' && list->ok) {
        const char *end = strchr(cursor, ':');
        const size_t length = (end != NULL) ? (size_t)(end - cursor) : strlen(cursor);
        if (length != 0) {
            colon_list_add_span(list, cursor, length);
        }
        if (end == NULL) {
            break;
        }
        cursor = end + 1;
    }
}

static bool append_runpath(const box_exec_env_request_t *request,
                           box_exec_colon_list_t *list) {
    if (!box_exec_read_elf_runpath_into(request->guest_elf, g_env_scratch.runpath,
                                        sizeof(g_env_scratch.runpath))) {
        return false;
    }
    bool changed = false;
    const char *cursor = g_env_scratch.runpath;
    while (*cursor != '\0' && list->ok) {
        const char *end = strchr(cursor, ':');
        const size_t length = (end != NULL) ? (size_t)(end - cursor) : strlen(cursor);
        if (length != 0 && length < PATH_MAX) {
            memcpy(g_env_scratch.item, cursor, length);
            g_env_scratch.item[length] = '\0';
            const char *target = box_io_apply_redirect_into(g_env_scratch.item,
                                                            g_env_scratch.mapped_item,
                                                            PATH_MAX);
            if (target != g_env_scratch.item) {
                colon_list_add(list, target);
                changed = true;
            }
        }
        if (end == NULL) {
            break;
        }
        cursor = end + 1;
    }
    return changed;
}

static bool append_sibling_lib(const box_exec_env_request_t *request,
                               box_exec_colon_list_t *list) {
    const char *slash = strrchr(request->guest_elf, '/');
    if (slash == NULL) {
        return false;
    }
    const size_t length = (size_t)(slash - request->guest_elf);
    if (length + 1 > sizeof(g_env_scratch.directory)) {
        return false;
    }
    memcpy(g_env_scratch.directory, request->guest_elf, length);
    g_env_scratch.directory[length] = '\0';
    if (strcmp(box_util_base_name(g_env_scratch.directory), "bin") != 0) {
        return false;
    }

    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, g_env_scratch.lib_directory,
                          sizeof(g_env_scratch.lib_directory));
    box_fixed_buffer_append(&writer, g_env_scratch.directory);
    box_fixed_buffer_append(&writer, "/../lib");
    struct stat info;
    memset(&info, 0, sizeof(info));
    if (!writer.ok || sys_fstatat(AT_FDCWD, g_env_scratch.lib_directory, &info, 0) != 0 ||
        !S_ISDIR(info.st_mode)) {
        return false;
    }
    colon_list_add(list, g_env_scratch.lib_directory);
    return true;
}

char *const *box_exec_build_exec_env(const box_exec_env_request_t *request) {
    if (request == NULL) {
        return NULL;
    }
    box_exec_env_scratch_t *s = &g_env_scratch;

    char *ld_library_path = s->ld_library_path;
    char *ld_preload = s->ld_preload;
    const size_t ld_library_path_size = sizeof(s->ld_library_path);
    const size_t ld_preload_size = sizeof(s->ld_preload);
    ld_preload[0] = '\0';

    bool has_ld_library_path = false;
    bool has_ld_preload = false;
    bool env_changed = false;

    box_exec_colon_list_t library_list;
    colon_list_init(&library_list, ld_library_path, ld_library_path_size);

    if (request->guest_elf != NULL && append_runpath(request, &library_list)) {
        env_changed = true;
    }
    if (request->guest_elf != NULL && library_list.length == 0 && library_list.ok &&
        append_sibling_lib(request, &library_list)) {
        env_changed = true;
    }

    for (size_t i = 0; request->envp != NULL && request->envp[i] != NULL; ++i) {
        const char *entry = request->envp[i];
        const char *equals = strchr(entry, '=');
        if (equals == NULL) {
            continue;
        }
        const size_t name_length = (size_t)(equals - entry);

        if (BOX_EXEC_ENV_IS(entry, name_length, "LD_LIBRARY_PATH")) {
            const bool changed = map_path_list_into(equals + 1, ':', s->mapped_library_path,
                                                    sizeof(s->mapped_library_path),
                                                    request->shim);
            append_colon_items(&library_list,
                               changed ? s->mapped_library_path : equals + 1);
            has_ld_library_path = true;
            env_changed = env_changed || changed;
        } else if (BOX_EXEC_ENV_IS(entry, name_length, "LD_PRELOAD")) {
            const bool changed = map_preload_list_into(equals + 1, s->mapped_preload,
                                                       sizeof(s->mapped_preload),
                                                       request->shim);
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, ld_preload, ld_preload_size);
            if (!box_fixed_buffer_append(&writer, changed ? s->mapped_preload : equals + 1)) {
                return NULL;
            }
            has_ld_preload = true;
            env_changed = env_changed || changed;
        }
    }

    if (library_list.length != 0) {
        has_ld_library_path = true;
        env_changed = true;
    }
    if (!library_list.ok) {
        return NULL;
    }

    if (request->inject_guest && request->shim != NULL &&
        request->shim->library[0] != '\0') {
        if (request->shim->directory[0] != '\0') {
            colon_list_add(&library_list, request->shim->directory);
            has_ld_library_path = true;
            if (!library_list.ok) {
                return NULL;
            }
        }

        if (!preload_list_has(ld_preload, request->shim->library)) {
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, s->merged_preload, sizeof(s->merged_preload));
            box_fixed_buffer_append(&writer, ld_preload);
            if (writer.length != 0) {
                box_fixed_buffer_append_char(&writer, ' ');
            }
            box_fixed_buffer_append(&writer, request->shim->library);
            if (!writer.ok) {
                return NULL;
            }
            memcpy(ld_preload, s->merged_preload, writer.length + 1);
        }
        has_ld_preload = true;
        env_changed = true;
    }

    if (!env_changed && !request->inject_guest) {
        return NULL;
    }

    char **final_env = s->final_env;
    size_t env_count = 0;
    bool overflow = false;

    for (size_t i = 0; request->envp != NULL && request->envp[i] != NULL; ++i) {
        const char *entry = request->envp[i];
        const char *equals = strchr(entry, '=');
        const size_t name_length = equals != NULL ? (size_t)(equals - entry) : 0;

        if (request->inject_guest && equals != NULL &&
            BOX_EXEC_ENV_IS(entry, name_length, BOX_PRELOAD_VPID_ENV_NAME)) {
            continue;
        }
        if (equals != NULL && has_ld_library_path &&
            BOX_EXEC_ENV_IS(entry, name_length, "LD_LIBRARY_PATH")) {
            continue;
        }
        if (equals != NULL && has_ld_preload &&
            BOX_EXEC_ENV_IS(entry, name_length, "LD_PRELOAD")) {
            continue;
        }
        if (env_count >= BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
            break;
        }
        final_env[env_count++] = (char *)entry;
    }

    if (!overflow && request->inject_guest) {
        const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
        if (env_count + BOX_EXEC_INJECTED_ENV_ENTRIES > BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
        } else {
            const int vpid = config != NULL ? config->vpid : BOX_PRELOAD_VPID_UNKNOWN;
            if (vpid >= 0) {
                if (env_count >= BOX_EXEC_ENV_CAPACITY) {
                    overflow = true;
                } else {
                    box_fixed_buffer_t writer;
                    box_fixed_buffer_init(&writer, s->box_vpid_entry,
                                          sizeof(s->box_vpid_entry));
                    box_fixed_buffer_append(&writer, BOX_PRELOAD_VPID_ENV_NAME);
                    box_fixed_buffer_append_char(&writer, '=');
                    box_fixed_buffer_append_decimal(&writer, vpid);
                    if (writer.ok) {
                        final_env[env_count++] = s->box_vpid_entry;
                    } else {
                        overflow = true;
                    }
                }
            }
        }
    }

    if (!overflow && has_ld_library_path) {
        if (env_count >= BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
        } else {
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, s->ld_library_entry, sizeof(s->ld_library_entry));
            box_fixed_buffer_append(&writer, "LD_LIBRARY_PATH=");
            box_fixed_buffer_append(&writer, ld_library_path);
            if (writer.ok) {
                final_env[env_count++] = s->ld_library_entry;
            } else {
                overflow = true;
            }
        }
    }
    if (!overflow && has_ld_preload) {
        if (env_count >= BOX_EXEC_ENV_CAPACITY) {
            overflow = true;
        } else {
            box_fixed_buffer_t writer;
            box_fixed_buffer_init(&writer, s->ld_preload_entry, sizeof(s->ld_preload_entry));
            box_fixed_buffer_append(&writer, "LD_PRELOAD=");
            box_fixed_buffer_append(&writer, ld_preload);
            if (writer.ok) {
                final_env[env_count++] = s->ld_preload_entry;
            } else {
                overflow = true;
            }
        }
    }

    final_env[env_count] = NULL;
    return overflow ? NULL : final_env;
}
