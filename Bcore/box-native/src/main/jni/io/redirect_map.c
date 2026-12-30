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

#include <string.h>

#include "common/util.h"

// 与 PathRedirect.java 一一对应，必须同步修改。
static const char g_virtual_marker[] = "/xin.micro.blackboxa64/virtual";
static const char g_virtual_files_marker[] = "/xin.micro.blackboxa64/files/virtual";
static const char g_data_data[] = "/data/data";
static const char g_data_user[] = "/data/user";
static const char g_data_user_de[] = "/data/user_de";
static const char g_data_app[] = "/data/app";
static const char g_data_misc[] = "/data/misc";
static const char g_data_app_tmp[] = "/data/app/~~";
static const char g_storage_emulated[] = "/storage/emulated";
static const char g_storage_emulated_slash[] = "/storage/emulated/";
static const char g_data_user_slash[] = "/data/user/";
static const char g_data_user_de_slash[] = "/data/user_de/";
static const char g_root[] = "/";

static const char *const g_external_aliases[] = {
        "/sdcard",
        "/mnt/sdcard",
        "/storage/self/primary",
        "/storage/emulated/legacy",
};

static bool root_usable(const char *root) {
    return root != NULL && root[0] != '\0' && strcmp(root, g_root) != 0;
}

static bool has_boundary(const char *path, const char *prefix) {
    const size_t length = strlen(prefix);
    if (strncmp(path, prefix, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}

static bool under_or_equal(const char *path, const char *root) {
    if (!root_usable(root)) {
        return false;
    }
    return has_boundary(path, root);
}

static bool contains_root(const char *path, const char *root) {
    return root_usable(root) && strstr(path, root) != NULL;
}

static const char *uid_end(const char *path, const char *prefix) {
    const size_t length = strlen(prefix);
    if (strncmp(path, prefix, length) != 0) {
        return NULL;
    }
    const char *cursor = path + length;
    if (*cursor < '0' || *cursor > '9') {
        return NULL;
    }
    while (*cursor >= '0' && *cursor <= '9') {
        ++cursor;
    }
    if (*cursor != '\0' && *cursor != '/') {
        return NULL;
    }
    return cursor;
}

static bool is_real_apk_name(const char *path) {
    const char *name = box_util_base_name(path);
    if (strcmp(name, "base.apk") == 0) {
        return true;
    }
    const size_t length = strlen(name);
    return strncmp(name, "split_", 6) == 0 && length > 10 &&
           strcmp(name + length - 4, ".apk") == 0;
}

static const char *alias_suffix(const char *path, const char *alias) {
    const size_t length = strlen(alias);
    if (strncmp(path, alias, length) != 0) {
        return NULL;
    }
    return path[length] == '\0' || path[length] == '/' ? path + length : NULL;
}

static bool external_app_dir_belongs_to_host(const char *suffix, const char *host_package) {
    if (suffix == NULL || host_package == NULL || host_package[0] == '\0') {
        return false;
    }
    static const char *const g_types[] = {
            "/Android/data/",
            "/Android/obb/",
            "/Android/media/",
    };
    const size_t host_length = strlen(host_package);
    for (size_t i = 0; i < sizeof(g_types) / sizeof(g_types[0]); ++i) {
        const size_t type_length = strlen(g_types[i]);
        if (strncmp(suffix, g_types[i], type_length) != 0) {
            continue;
        }
        const char *rest = suffix + type_length;
        return strncmp(rest, host_package, host_length) == 0 &&
               (rest[host_length] == '\0' || rest[host_length] == '/');
    }
    return false;
}

static bool external_belongs_to_host(const char *path, const char *host_package) {
    if (host_package == NULL || host_package[0] == '\0') {
        return false;
    }
    static const char g_emulated_prefix[] = "/storage/emulated/";
    const size_t prefix_length = sizeof(g_emulated_prefix) - 1;
    if (strncmp(path, g_emulated_prefix, prefix_length) == 0) {
        const char *cursor = path + prefix_length;
        if (*cursor >= '0' && *cursor <= '9') {
            while (*cursor >= '0' && *cursor <= '9') {
                ++cursor;
            }
            if (*cursor == '/') {
                return external_app_dir_belongs_to_host(cursor, host_package);
            }
        }
    }
    for (size_t i = 0; i < sizeof(g_external_aliases) / sizeof(g_external_aliases[0]); ++i) {
        const char *suffix = alias_suffix(path, g_external_aliases[i]);
        if (external_app_dir_belongs_to_host(suffix, host_package)) {
            return true;
        }
    }
    return false;
}

static bool belongs_to_host(const char *path, const char *host_package) {
    if (host_package == NULL || host_package[0] == '\0') {
        return false;
    }
    const size_t package_length = strlen(host_package);
    const size_t data_data_length = sizeof(g_data_data) - 1;
    if (strncmp(path, g_data_data, data_data_length) == 0 && path[data_data_length] == '/') {
        const char *rest = path + data_data_length + 1;
        return strncmp(rest, host_package, package_length) == 0 &&
               (rest[package_length] == '\0' || rest[package_length] == '/');
    }

    const char *suffix = uid_end(path, g_data_user_slash);
    if (suffix == NULL) {
        suffix = uid_end(path, g_data_user_de_slash);
    }
    if (suffix == NULL || *suffix != '/') {
        return false;
    }
    const char *rest = suffix + 1;
    return strncmp(rest, host_package, package_length) == 0 &&
           (rest[package_length] == '\0' || rest[package_length] == '/');
}

static const char *reverse_under_root(const char *path, const char *root, char *out,
                                      size_t out_size) {
    if (!under_or_equal(path, root)) {
        return NULL;
    }
    const size_t root_length = strlen(root);
    const char *suffix = path + root_length;
    for (;;) {
        if (strncmp(suffix, root, root_length) != 0 ||
            (suffix[root_length] != '\0' && suffix[root_length] != '/')) {
            break;
        }
        suffix += root_length;
    }
    if (*suffix == '\0') {
        suffix = g_root;
    }
    const size_t suffix_length = strlen(suffix);
    if (suffix_length >= out_size) {
        return NULL;
    }
    memcpy(out, suffix, suffix_length + 1);
    return out;
}

bool box_io_map_guest_path(const char *path, const box_io_redirect_snapshot_t *config,
                           char *out, size_t out_size) {
    if (path == NULL || path[0] != '/' || out == NULL || out_size == 0) {
        return false;
    }
    if (config == NULL) {
        return false;
    }
    if (strstr(path, g_virtual_marker) != NULL ||
        strstr(path, g_virtual_files_marker) != NULL) {
        return false;
    }
    if (contains_root(path, config->internal_prefix) ||
        contains_root(path, config->external_prefix)) {
        return false;
    }
    if (under_or_equal(path, config->internal_prefix) ||
        under_or_equal(path, config->external_prefix)) {
        return false;
    }
    if (belongs_to_host(path, config->host_package)) {
        return false;
    }
    if (external_belongs_to_host(path, config->host_package)) {
        return false;
    }
    if (strncmp(path, g_data_app_tmp, sizeof(g_data_app_tmp) - 1) == 0 &&
        is_real_apk_name(path)) {
        return false;
    }

    const bool has_internal = root_usable(config->internal_prefix);
    const bool has_external = root_usable(config->external_prefix);
    if (!has_internal && !has_external) {
        return false;
    }

    box_fixed_buffer_t sink;
    box_fixed_buffer_init(&sink, out, out_size);

    if (has_internal && (uid_end(path, g_data_user_slash) != NULL ||
                         uid_end(path, g_data_user_de_slash) != NULL)) {
        box_fixed_buffer_append(&sink, config->internal_prefix);
        box_fixed_buffer_append(&sink, path);
    } else if (has_internal &&
               (strcmp(path, g_data_user) == 0 || strcmp(path, g_data_user_de) == 0)) {
        box_fixed_buffer_append(&sink, config->internal_prefix);
        box_fixed_buffer_append(&sink, path);
    } else if (has_internal && has_boundary(path, g_data_data)) {
        box_fixed_buffer_append(&sink, config->internal_prefix);
        box_fixed_buffer_append(&sink, g_data_user);
        box_fixed_buffer_append(&sink, g_root);
        box_fixed_buffer_append_decimal(&sink, config->user_id);
        box_fixed_buffer_append(&sink, path + sizeof(g_data_data) - 1);
    } else if (has_internal && (has_boundary(path, g_data_app) ||
                                has_boundary(path, g_data_misc))) {
        box_fixed_buffer_append(&sink, config->internal_prefix);
        box_fixed_buffer_append(&sink, path);
    } else if (has_external) {
        for (size_t i = 0; i < sizeof(g_external_aliases) / sizeof(g_external_aliases[0]); ++i) {
            const char *suffix = alias_suffix(path, g_external_aliases[i]);
            if (suffix == NULL) {
                continue;
            }
            box_fixed_buffer_append(&sink, config->external_prefix);
            box_fixed_buffer_append(&sink, g_storage_emulated);
            box_fixed_buffer_append(&sink, g_root);
            box_fixed_buffer_append_decimal(&sink, config->user_id);
            box_fixed_buffer_append(&sink, suffix);
            break;
        }
        if (!sink.ok) {
            return false;
        }
        if (sink.length == 0 && strcmp(path, g_storage_emulated) == 0) {
            box_fixed_buffer_append(&sink, config->external_prefix);
            box_fixed_buffer_append(&sink, path);
        }
        if (sink.length == 0 && uid_end(path, g_storage_emulated_slash) != NULL) {
            box_fixed_buffer_append(&sink, config->external_prefix);
            box_fixed_buffer_append(&sink, path);
        }
    }
    return sink.ok && sink.length != 0;
}

bool box_io_path_is_virtual_under(const char *path, const box_io_redirect_snapshot_t *config) {
    if (path == NULL || config == NULL || box_util_path_has_parent_segment(path)) {
        return false;
    }
    return under_or_equal(path, config->internal_prefix) ||
           under_or_equal(path, config->external_prefix);
}

const char *box_io_reverse_map_path(const char *path, const box_io_redirect_snapshot_t *config,
                                    char *out, size_t out_size) {
    if (path == NULL || out == NULL || out_size == 0 || config == NULL) {
        return NULL;
    }
    const char *result = reverse_under_root(path, config->internal_prefix, out, out_size);
    if (result != NULL) {
        return result;
    }
    return reverse_under_root(path, config->external_prefix, out, out_size);
}
