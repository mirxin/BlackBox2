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
#include "config/config.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"

#define BOX_CONFIG_SHORT_NAME 64

static const char *const g_bootstrap_self_libraries[] = {
    "libvmcore.so",  "libvmpreload.so", "libdobby.so",
    "liblsplant.so", "liblzma.so",      "libbytehook.so",
    "libshadowhook.so", "libshadowhook_nothing.so", "liblsplt.so",
};

static const char *const g_bootstrap_hidden_libraries[] = {
    "bytehook", "vmcore",   "vmpreload", "lzma",  "dobby",
    "lsplant",  "shadowhook", "shadowhook_nothing", "lsplt",
};

static const char *const g_bootstrap_shim_libraries[] = {
    "libvmpreload.so", "libdobby.so",           "libbytehook.so",
    "libshadowhook.so", "libshadowhook_nothing.so", "liblsplt.so",
    "libc++_shared.so",
};

static const char *const g_bootstrap_owned_directories[] = {
    "/virtual/cache/",
    "/virtual/system/",
    "/files/.shim/",
};

typedef struct config_snapshot {
    size_t hidden_count;
    char hidden[BOX_CONFIG_MAX_LIBRARIES][BOX_CONFIG_SHORT_NAME];

    size_t self_count;
    char self[BOX_CONFIG_MAX_LIBRARIES][BOX_CONFIG_MAX_LIBRARY_NAME];

    size_t shim_count;
    char shim[BOX_CONFIG_MAX_LIBRARIES][BOX_CONFIG_MAX_LIBRARY_NAME];

    size_t directory_count;
    char directories[BOX_CONFIG_MAX_DIRECTORIES][BOX_CONFIG_MAX_DIRECTORY_LENGTH];
} config_snapshot_t;

// Published snapshots are immutable and never freed: a forked child may still read an old one.
static _Atomic(config_snapshot_t *) g_bootstrap = NULL;
static _Atomic(config_snapshot_t *) g_snapshot = NULL;
static _Atomic(box_config_publish_listener_t) g_listener = NULL;
static _Atomic(char *) g_host_package = NULL;
static pthread_mutex_t g_publish_mutex = PTHREAD_MUTEX_INITIALIZER;

static void copy_text(char *out, size_t size, const char *source) {
    if (out == NULL || size == 0) {
        return;
    }
    if (source == NULL) {
        out[0] = '\0';
        return;
    }
    size_t length = strnlen(source, size);
    if (length >= size) {
        length = size - 1;
    }
    memcpy(out, source, length);
    out[length] = '\0';
}

static const char *basename_of(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static void normalize_short(const char *input, char *out, size_t size) {
    if (out == NULL || size == 0) {
        return;
    }
    const char *name = basename_of(input);
    if (name == NULL) {
        out[0] = '\0';
        return;
    }
    if (strncmp(name, "lib", 3) == 0) {
        name += 3;
    }
    size_t length = strlen(name);
    if (length >= 3 && strcmp(name + length - 3, ".so") == 0) {
        length -= 3;
    }
    if (length >= size) {
        length = size - 1;
    }
    memcpy(out, name, length);
    out[length] = '\0';
}

static bool short_name_matches(const char *basename, const char *entry) {
    if (basename == NULL || entry == NULL || entry[0] == '\0') {
        return false;
    }
    if (strcmp(basename, entry) == 0) {
        return true;
    }
    const size_t entry_length = strlen(entry);
    if (strncmp(basename, entry, entry_length) == 0 &&
        strcmp(basename + entry_length, ".so") == 0) {
        return true;
    }
    if (strncmp(basename, "lib", 3) != 0) {
        return false;
    }
    const char *stripped = basename + 3;
    if (strcmp(stripped, entry) == 0) {
        return true;
    }
    return strncmp(stripped, entry, entry_length) == 0 &&
           strcmp(stripped + entry_length, ".so") == 0;
}

static void fill_bootstrap(config_snapshot_t *snapshot) {
    const size_t hidden_total =
            sizeof(g_bootstrap_hidden_libraries) / sizeof(g_bootstrap_hidden_libraries[0]);
    for (size_t i = 0; i < hidden_total; ++i) {
        if (snapshot->hidden_count >= BOX_CONFIG_MAX_LIBRARIES) {
            break;
        }
        normalize_short(g_bootstrap_hidden_libraries[i],
                        snapshot->hidden[snapshot->hidden_count], BOX_CONFIG_SHORT_NAME);
        ++snapshot->hidden_count;
    }
    const size_t self_total =
            sizeof(g_bootstrap_self_libraries) / sizeof(g_bootstrap_self_libraries[0]);
    for (size_t i = 0; i < self_total; ++i) {
        if (snapshot->self_count >= BOX_CONFIG_MAX_LIBRARIES) {
            break;
        }
        copy_text(snapshot->self[snapshot->self_count], BOX_CONFIG_MAX_LIBRARY_NAME,
                  g_bootstrap_self_libraries[i]);
        ++snapshot->self_count;
    }
    const size_t shim_total =
            sizeof(g_bootstrap_shim_libraries) / sizeof(g_bootstrap_shim_libraries[0]);
    for (size_t i = 0; i < shim_total; ++i) {
        if (snapshot->shim_count >= BOX_CONFIG_MAX_LIBRARIES) {
            break;
        }
        copy_text(snapshot->shim[snapshot->shim_count], BOX_CONFIG_MAX_LIBRARY_NAME,
                  g_bootstrap_shim_libraries[i]);
        ++snapshot->shim_count;
    }
    const size_t directory_total =
            sizeof(g_bootstrap_owned_directories) / sizeof(g_bootstrap_owned_directories[0]);
    for (size_t i = 0; i < directory_total; ++i) {
        if (snapshot->directory_count >= BOX_CONFIG_MAX_DIRECTORIES) {
            break;
        }
        copy_text(snapshot->directories[snapshot->directory_count],
                  BOX_CONFIG_MAX_DIRECTORY_LENGTH, g_bootstrap_owned_directories[i]);
        ++snapshot->directory_count;
    }
}

static const config_snapshot_t *bootstrap(void) {
    config_snapshot_t *snapshot = atomic_load_explicit(&g_bootstrap, memory_order_acquire);
    if (snapshot != NULL) {
        return snapshot;
    }
    config_snapshot_t *fresh = (config_snapshot_t *)calloc(1, sizeof(*fresh));
    if (fresh == NULL) {
        return NULL;
    }
    fill_bootstrap(fresh);
    config_snapshot_t *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&g_bootstrap, &expected, fresh,
                                                 memory_order_release,
                                                 memory_order_acquire)) {
        free(fresh);
        snapshot = expected;
    } else {
        snapshot = fresh;
    }
    return snapshot;
}

static const config_snapshot_t *current(void) {
    config_snapshot_t *loaded = atomic_load_explicit(&g_snapshot, memory_order_acquire);
    if (loaded != NULL) {
        return loaded;
    }
    static config_snapshot_t empty_snapshot;
    const config_snapshot_t *fallback = bootstrap();
    return fallback != NULL ? fallback : &empty_snapshot;
}

static void fill_from_sets(config_snapshot_t *snapshot, const box_config_library_sets_t *sets) {
    if (sets->has_hidden) {
        snapshot->hidden_count = 0;
        for (size_t i = 0; i < sets->hidden.count; ++i) {
            if (snapshot->hidden_count >= BOX_CONFIG_MAX_LIBRARIES) {
                LOGW("config: hidden library list truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_LIBRARIES);
                break;
            }
            const char *raw = box_name_list_at(&sets->hidden, i);
            if (raw == NULL || raw[0] == '\0') {
                continue;
            }
            char *slot = snapshot->hidden[snapshot->hidden_count];
            normalize_short(raw, slot, BOX_CONFIG_SHORT_NAME);
            if (slot[0] != '\0') {
                ++snapshot->hidden_count;
            }
        }
    }
    if (sets->has_self) {
        snapshot->self_count = 0;
        for (size_t i = 0; i < sets->self.count; ++i) {
            if (snapshot->self_count >= BOX_CONFIG_MAX_LIBRARIES) {
                LOGW("config: self library list truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_LIBRARIES);
                break;
            }
            const char *raw = box_name_list_at(&sets->self, i);
            if (raw == NULL || raw[0] == '\0') {
                continue;
            }
            const char *base = basename_of(raw);
            if (base == NULL || base[0] == '\0') {
                continue;
            }
            copy_text(snapshot->self[snapshot->self_count], BOX_CONFIG_MAX_LIBRARY_NAME, base);
            ++snapshot->self_count;
        }
    }
    if (sets->has_shim) {
        snapshot->shim_count = 0;
        for (size_t i = 0; i < sets->shim.count; ++i) {
            if (snapshot->shim_count >= BOX_CONFIG_MAX_LIBRARIES) {
                LOGW("config: shim library list truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_LIBRARIES);
                break;
            }
            const char *raw = box_name_list_at(&sets->shim, i);
            if (raw == NULL || raw[0] == '\0') {
                continue;
            }
            const char *base = basename_of(raw);
            if (base == NULL || base[0] == '\0') {
                continue;
            }
            copy_text(snapshot->shim[snapshot->shim_count], BOX_CONFIG_MAX_LIBRARY_NAME, base);
            ++snapshot->shim_count;
        }
    }
    if (sets->has_directories) {
        snapshot->directory_count = 0;
        for (size_t i = 0; i < sets->directories.count; ++i) {
            if (snapshot->directory_count >= BOX_CONFIG_MAX_DIRECTORIES) {
                LOGW("config: owned directory list truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_DIRECTORIES);
                break;
            }
            const char *raw = box_name_list_at(&sets->directories, i);
            if (raw == NULL || raw[0] == '\0') {
                continue;
            }
            copy_text(snapshot->directories[snapshot->directory_count],
                      BOX_CONFIG_MAX_DIRECTORY_LENGTH, raw);
            ++snapshot->directory_count;
        }
    }
}

static size_t commit(const box_config_library_sets_t *sets) {
    pthread_mutex_lock(&g_publish_mutex);
    const config_snapshot_t *previous = atomic_load_explicit(&g_snapshot, memory_order_acquire);
    config_snapshot_t *fresh = (config_snapshot_t *)calloc(1, sizeof(*fresh));
    if (fresh == NULL) {
        pthread_mutex_unlock(&g_publish_mutex);
        LOGE("config: out of memory, published list unchanged");
        return 0;
    }
    if (previous != NULL) {
        memcpy(fresh, previous, sizeof(*fresh));
    } else {
        fill_bootstrap(fresh);
    }
    fill_from_sets(fresh, sets);
    const size_t hidden_count = fresh->hidden_count;
    atomic_store_explicit(&g_snapshot, fresh, memory_order_release);
    const box_config_publish_listener_t listener =
            atomic_load_explicit(&g_listener, memory_order_acquire);
    pthread_mutex_unlock(&g_publish_mutex);

    LOGI("config: published %zu hidden / %zu self / %zu shim / %zu owned entries",
         hidden_count, box_config_self_library_count(), box_config_shim_library_count(),
         box_config_directory_count());
    if (listener != NULL) {
        listener();
    }
    return hidden_count;
}

void box_config_library_sets_init(box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return;
    }
    memset(sets, 0, sizeof(*sets));
    box_name_list_acquire(&sets->hidden, BOX_CONFIG_MAX_LIBRARIES,
                          BOX_CONFIG_MAX_LIBRARY_NAME + 1);
    box_name_list_acquire(&sets->self, BOX_CONFIG_MAX_LIBRARIES,
                          BOX_CONFIG_MAX_LIBRARY_NAME + 1);
    box_name_list_acquire(&sets->shim, BOX_CONFIG_MAX_LIBRARIES,
                          BOX_CONFIG_MAX_LIBRARY_NAME + 1);
    box_name_list_acquire(&sets->directories, BOX_CONFIG_MAX_DIRECTORIES,
                          BOX_CONFIG_MAX_DIRECTORY_LENGTH + 1);
}

void box_config_library_sets_free(box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return;
    }
    box_name_list_release(&sets->hidden);
    box_name_list_release(&sets->shim);
    box_name_list_release(&sets->self);
    box_name_list_release(&sets->directories);
    memset(sets, 0, sizeof(*sets));
}

bool box_config_library_sets_is_empty(const box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return true;
    }
    return !sets->has_hidden && !sets->has_self && !sets->has_shim && !sets->has_directories;
}

size_t box_config_publish(const box_config_library_sets_t *sets) {
    if (sets == NULL || box_config_library_sets_is_empty(sets)) {
        return 0;
    }
    return commit(sets);
}

size_t box_config_publish_hidden(const box_name_list_t *hidden) {
    if (hidden == NULL) {
        return 0;
    }
    box_config_library_sets_t sets;
    memset(&sets, 0, sizeof(sets));
    sets.has_hidden = true;
    sets.hidden = *hidden;
    return commit(&sets);
}

void box_config_set_publish_listener(box_config_publish_listener_t listener) {
    atomic_store_explicit(&g_listener, listener, memory_order_release);
}

bool box_config_is_self_library(const char *basename) {
    if (basename == NULL || basename[0] == '\0') {
        return false;
    }
    const config_snapshot_t *snapshot = current();
    const char *name = basename_of(basename);
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    for (size_t i = 0; i < snapshot->self_count; ++i) {
        if (strcmp(name, snapshot->self[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool box_config_is_hidden_library(const char *path_or_name) {
    if (path_or_name == NULL || path_or_name[0] == '\0') {
        return false;
    }
    const config_snapshot_t *snapshot = current();
    const char *name = basename_of(path_or_name);
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    for (size_t i = 0; i < snapshot->hidden_count; ++i) {
        if (short_name_matches(name, snapshot->hidden[i])) {
            return true;
        }
    }
    for (size_t i = 0; i < snapshot->self_count; ++i) {
        if (strcmp(name, snapshot->self[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool box_config_is_owned_directory(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return false;
    }
    const config_snapshot_t *snapshot = current();
    for (size_t i = 0; i < snapshot->directory_count; ++i) {
        if (snapshot->directories[i][0] != '\0' &&
            strstr(path, snapshot->directories[i]) != NULL) {
            return true;
        }
    }
    return false;
}

void box_config_set_host_package(const char *package_name) {
    if (package_name == NULL || package_name[0] == '\0') {
        return;
    }
    char *current = atomic_load_explicit(&g_host_package, memory_order_acquire);
    if (current != NULL && strcmp(current, package_name) == 0) {
        return;
    }
    const size_t length = strnlen(package_name, 256);
    if (length == 0 || length >= 256) {
        return;
    }
    char *copy = (char *)calloc(length + 1, 1);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, package_name, length);
    char *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&g_host_package, &expected, copy,
                                                 memory_order_release,
                                                 memory_order_acquire)) {
        free(copy);
        return;
    }
    free(expected);
}

const char *box_config_host_package(void) {
    return atomic_load_explicit(&g_host_package, memory_order_acquire);
}

bool box_config_is_shim_library(const char *basename) {
    if (basename == NULL || basename[0] == '\0') {
        return false;
    }
    const config_snapshot_t *snapshot = current();
    const char *name = basename_of(basename);
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    for (size_t i = 0; i < snapshot->shim_count; ++i) {
        if (strcmp(name, snapshot->shim[i]) == 0) {
            return true;
        }
    }
    return false;
}

size_t box_config_self_library_count(void) {
    return current()->self_count;
}

const char *box_config_self_library_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->self_count ? snapshot->self[index] : NULL;
}

size_t box_config_hidden_library_count(void) {
    return current()->hidden_count;
}

const char *box_config_hidden_library_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->hidden_count ? snapshot->hidden[index] : NULL;
}

size_t box_config_directory_count(void) {
    return current()->directory_count;
}

const char *box_config_directory_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->directory_count ? snapshot->directories[index] : NULL;
}

size_t box_config_shim_library_count(void) {
    return current()->shim_count;
}

const char *box_config_shim_library_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->shim_count ? snapshot->shim[index] : NULL;
}
