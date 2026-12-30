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
#include "hide/hide.h"

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "config/config.h"

static bool segment_starts_with_package(const char *segment, const char *package) {
    const size_t length = strlen(package);
    if (strncmp(segment, package, length) != 0) {
        return false;
    }
    const char next = segment[length];
    return next == '\0' || next == '/' || next == '-';
}

static bool has_package_component(const char *path, const char *package, const char *prefix) {
    if (path == NULL || package == NULL || package[0] == '\0') {
        return false;
    }
    if (prefix != NULL) {
        const size_t prefix_length = strlen(prefix);
        if (strncmp(path, prefix, prefix_length) != 0) {
            return false;
        }
        path += prefix_length;
    }
    const char *cursor = path;
    while ((cursor = strchr(cursor, '/')) != NULL) {
        ++cursor;
        if (segment_starts_with_package(cursor, package)) {
            return true;
        }
    }
    return path[0] != '\0' && segment_starts_with_package(path, package);
}

static bool is_user_data_prefix(const char *path) {
    if (strncmp(path, "/data/data/", 11) == 0) {
        return true;
    }
    if (strncmp(path, "/data/user/", 11) != 0) {
        return false;
    }
    const char *cursor = path + 11;
    while (*cursor >= '0' && *cursor <= '9') {
        ++cursor;
    }
    return *cursor == '/' && cursor > path + 11;
}

static const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool has_class_artifact_suffix(const char *path) {
    static const char *const suffixes[] = {
            ".apk", ".dex", ".vdex", ".odex", ".art", ".oat", ".odex.gz",
    };
    const char *base = path_basename(path);
    for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); ++i) {
        const size_t length = strlen(suffixes[i]);
        const size_t base_length = strlen(base);
        if (base_length >= length && strcmp(base + base_length - length, suffixes[i]) == 0) {
            return true;
        }
    }
    return false;
}

static bool contains_span(const char *path, const char *span) {
    return path != NULL && span != NULL && span[0] != '\0' && strstr(path, span) != NULL;
}

bool box_hide_classhide_path(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }
    if (box_config_is_owned_directory(path)) {
        return true;
    }
    if (contains_span(path, "/.art_cache_") || contains_span(path, "/.artwork/")) {
        return true;
    }

    const char *package = box_config_host_package();
    if (package == NULL || package[0] == '\0') {
        return false;
    }

    if (strncmp(path, "/data/app/", 10) == 0 &&
        has_package_component(path + 10, package, NULL)) {
        return true;
    }
    if (is_user_data_prefix(path) && !contains_span(path, "/virtual/") &&
        has_package_component(path, package, NULL) && has_class_artifact_suffix(path)) {
        return true;
    }
    return false;
}
