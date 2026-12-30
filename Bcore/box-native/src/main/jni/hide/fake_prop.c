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

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include <sys/system_properties.h>

#include "hook/hook.h"
#include "log.h"

#define BOX_HIDE_MAX_FAKE_NAME_LENGTH 128
#define BOX_HIDE_MAX_FAKE_VALUE_LENGTH PROP_VALUE_MAX
#define BOX_HIDE_MAX_FAKE_PROPS 64

typedef struct box_hide_fake_prop {
    _Atomic(uint32_t) version;
    uint32_t name_hash;
    char name[BOX_HIDE_MAX_FAKE_NAME_LENGTH];
    char value[BOX_HIDE_MAX_FAKE_VALUE_LENGTH];
} box_hide_fake_prop_t;

static box_hide_fake_prop_t g_fake_props[BOX_HIDE_MAX_FAKE_PROPS];

static pthread_mutex_t g_writer_mutex = PTHREAD_MUTEX_INITIALIZER;

static void writer_lock(void) {
    pthread_mutex_lock(&g_writer_mutex);
}

static void writer_unlock(void) {
    pthread_mutex_unlock(&g_writer_mutex);
}

typedef struct box_hide_fake_value {
    char bytes[BOX_HIDE_MAX_FAKE_VALUE_LENGTH];
} box_hide_fake_value_t;

static uint32_t hash_name(const char *name) {
    uint32_t hash = 2166136261u;
    while (name != NULL && *name != '\0') {
        hash ^= (uint32_t)(unsigned char)*name;
        hash *= 16777619u;
        ++name;
    }
    return hash;
}

static bool lookup_value(const char *name, box_hide_fake_value_t *out) {
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    const uint32_t wanted_hash = hash_name(name);
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        box_hide_fake_prop_t *prop = &g_fake_props[i];
        const uint32_t version = atomic_load_explicit(&prop->version, memory_order_acquire);
        if ((version & 1u) != 0) {
            continue;
        }
        if (prop->name[0] == '\0') {
            continue;
        }
        if (prop->name_hash != wanted_hash) {
            continue;
        }
        if (strncmp(prop->name, name, BOX_HIDE_MAX_FAKE_NAME_LENGTH) != 0) {
            continue;
        }
        memcpy(out->bytes, prop->value, sizeof(out->bytes));
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&prop->version, memory_order_relaxed) != version) {
            continue;
        }
        return true;
    }
    return false;
}

static bool table_empty(void) {
    writer_lock();
    bool empty = true;
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        if (g_fake_props[i].name[0] != '\0') {
            empty = false;
            break;
        }
    }
    writer_unlock();
    return empty;
}

static size_t copy_value(char *dest, size_t dest_size, const char *value) {
    if (dest == NULL || dest_size == 0 || value == NULL) {
        return 0;
    }
    const size_t length = strnlen(value, dest_size - 1);
    if (length != 0) {
        memcpy(dest, value, length);
    }
    dest[length] = '\0';
    return length;
}

typedef int (*box_hide_prop_get_fn_t)(const char *, char *);
typedef void (*box_hide_prop_callback_t)(void *, const char *, const char *, uint32_t);
typedef void (*box_hide_prop_read_callback_fn_t)(const prop_info *, box_hide_prop_callback_t,
                                                 void *);
typedef int (*box_hide_prop_read_fn_t)(const prop_info *, char *, char *);

static box_hook_slot_t g_get = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_read = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_read_callback = BOX_HOOK_SLOT_INIT;

static box_hide_prop_get_fn_t real_get(void) {
    return (box_hide_prop_get_fn_t)box_hook_slot_get(&g_get);
}

static box_hide_prop_read_fn_t real_read(void) {
    return (box_hide_prop_read_fn_t)box_hook_slot_get(&g_read);
}

static box_hide_prop_read_callback_fn_t real_read_callback(void) {
    return (box_hide_prop_read_callback_fn_t)box_hook_slot_get(&g_read_callback);
}

static int hooked_get(const char *name, char *value) {
    box_hide_fake_value_t fake;
    if (value != NULL && lookup_value(name, &fake)) {
        return (int)copy_value(value, BOX_HIDE_MAX_FAKE_VALUE_LENGTH, fake.bytes);
    }
    box_hide_prop_get_fn_t original = real_get();
    if (original != NULL) {
        return original(name, value);
    }
    if (value != NULL) {
        value[0] = '\0';
    }
    return 0;
}

typedef struct box_hide_name_capture {
    char *name;
    size_t size;
    bool captured;
} box_hide_name_capture_t;

static void capture_name(void *raw, const char *name, const char *value, uint32_t serial) {
    (void)value;
    (void)serial;
    box_hide_name_capture_t *capture = (box_hide_name_capture_t *)raw;
    if (name == NULL || capture->captured) {
        return;
    }
    const size_t length = strnlen(name, capture->size - 1);
    memcpy(capture->name, name, length);
    capture->name[length] = '\0';
    capture->captured = true;
}

static bool name_of(const prop_info *info, char *out, size_t out_size) {
    box_hide_prop_read_callback_fn_t read_callback = real_read_callback();
    if (read_callback == NULL || info == NULL || out == NULL || out_size == 0) {
        return false;
    }
    box_hide_name_capture_t capture;
    capture.name = out;
    capture.size = out_size;
    capture.captured = false;
    read_callback(info, &capture_name, &capture);
    return capture.captured;
}

static int hooked_read(const prop_info *info, char *name, char *value) {
    box_hide_prop_read_fn_t original = real_read();
    if (original == NULL) {
        if (value != NULL) {
            value[0] = '\0';
        }
        return 0;
    }
    const int result = original(info, name, value);
    if (value == NULL) {
        return result;
    }
    char fallback_name[BOX_HIDE_MAX_FAKE_NAME_LENGTH];
    const char *key = name;
    if (key == NULL) {
        if (!name_of(info, fallback_name, sizeof(fallback_name))) {
            return result;
        }
        key = fallback_name;
    }
    box_hide_fake_value_t fake;
    if (lookup_value(key, &fake)) {
        return (int)copy_value(value, BOX_HIDE_MAX_FAKE_VALUE_LENGTH, fake.bytes);
    }
    return result;
}

typedef struct box_hide_substitute_cookie {
    box_hide_prop_callback_t callback;
    void *cookie;
} box_hide_substitute_cookie_t;

static void substituting_callback(void *raw, const char *name, const char *value,
                                  uint32_t serial) {
    box_hide_substitute_cookie_t *context = (box_hide_substitute_cookie_t *)raw;
    box_hide_fake_value_t fake;
    if (lookup_value(name, &fake)) {
        context->callback(context->cookie, name, fake.bytes, serial);
        return;
    }
    context->callback(context->cookie, name, value, serial);
}

static void hooked_read_callback(const prop_info *info, box_hide_prop_callback_t callback,
                                 void *cookie) {
    box_hide_prop_read_callback_fn_t original = real_read_callback();
    if (callback == NULL || original == NULL) {
        return;
    }
    box_hide_substitute_cookie_t context;
    context.callback = callback;
    context.cookie = cookie;
    original(info, &substituting_callback, &context);
}

typedef struct box_hide_default_prop {
    const char *name;
    const char *value;
} box_hide_default_prop_t;

static const box_hide_default_prop_t g_default_fake_props[] = {
        {"ro.product.brand", "samsung"},
        {"ro.product.model", "SM-F9560"},
        {"ro.product.device", "q6q"},
        {"ro.product.manufacturer", "samsung"},
};

static box_hook_once_t g_install_once = BOX_HOOK_ONCE_INIT;
static _Atomic int g_installed_count = 0;

static int do_install(void) {
    if (table_empty()) {
        for (size_t i = 0; i < sizeof(g_default_fake_props) / sizeof(g_default_fake_props[0]); ++i) {
            box_hide_set_fake_property(g_default_fake_props[i].name,
                                       g_default_fake_props[i].value);
        }
    }

    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (!box_hook_installer_valid(&installer)) {
        return 0;
    }

    box_hook_installer_hook(&installer, "__system_property_get",
                            (dobby_dummy_func_t)(void (*)(void))&hooked_get, &g_get, false);
    box_hook_installer_hook(&installer, "__system_property_read",
                            (dobby_dummy_func_t)(void (*)(void))&hooked_read, &g_read, false);
    box_hook_installer_hook(&installer, "__system_property_read_callback",
                            (dobby_dummy_func_t)(void (*)(void))&hooked_read_callback,
                            &g_read_callback, false);

    if (!box_hook_slot_available(&g_get) || !box_hook_slot_available(&g_read) ||
        !box_hook_slot_available(&g_read_callback)) {
        LOGE("fake_prop: missing original for get=%d read=%d read_callback=%d; "
             "non-faked properties will read as empty",
             box_hook_slot_available(&g_get) ? 1 : 0,
             box_hook_slot_available(&g_read) ? 1 : 0,
             box_hook_slot_available(&g_read_callback) ? 1 : 0);
    }

    LOGI("fake_prop: installed %zu hook(s)", box_hook_installer_installed_count(&installer));
    return (int)box_hook_installer_installed_count(&installer);
}

int box_hide_install_fake_prop_hooks(void) {
    if (!box_hook_once_begin(&g_install_once)) {
        return atomic_load_explicit(&g_installed_count, memory_order_acquire);
    }
    const int count = do_install();
    atomic_store_explicit(&g_installed_count, count, memory_order_release);
    box_hook_once_finish(&g_install_once);
    return count;
}

bool box_hide_set_fake_property(const char *name, const char *value) {
    if (name == NULL || value == NULL) {
        return false;
    }
    const size_t name_length = strnlen(name, BOX_HIDE_MAX_FAKE_NAME_LENGTH);
    const size_t value_length = strnlen(value, BOX_HIDE_MAX_FAKE_VALUE_LENGTH);
    if (name_length == 0 || name_length >= BOX_HIDE_MAX_FAKE_NAME_LENGTH) {
        return false;
    }
    if (value_length >= BOX_HIDE_MAX_FAKE_VALUE_LENGTH) {
        return false;
    }

    bool stored = false;
    bool table_full = false;
    writer_lock();
    box_hide_fake_prop_t *slot = NULL;
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        if (g_fake_props[i].name[0] != '\0' && strcmp(g_fake_props[i].name, name) == 0) {
            slot = &g_fake_props[i];
            break;
        }
    }
    if (slot == NULL) {
        for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
            if (g_fake_props[i].name[0] == '\0') {
                slot = &g_fake_props[i];
                break;
            }
        }
    }
    if (slot == NULL) {
        table_full = true;
    } else {
        const uint32_t version = atomic_load_explicit(&slot->version, memory_order_relaxed);
        atomic_store_explicit(&slot->version, version | 1u, memory_order_relaxed);
        atomic_thread_fence(memory_order_release);
        memset(slot->name, 0, sizeof(slot->name));
        memset(slot->value, 0, sizeof(slot->value));
        slot->name_hash = hash_name(name);
        memcpy(slot->name, name, name_length);
        memcpy(slot->value, value, value_length);
        atomic_store_explicit(&slot->version, (version | 1u) + 1u, memory_order_release);
        stored = true;
    }
    writer_unlock();

    if (table_full) {
        LOGW("fake_prop: table full, drop %s", name);
        return false;
    }
    if (stored) {
        LOGI("fake_prop: %s = %s", name, value);
    }
    return stored;
}

void box_hide_clear_fake_properties(void) {
    writer_lock();
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        box_hide_fake_prop_t *prop = &g_fake_props[i];
        if (prop->name[0] == '\0') {
            continue;
        }
        const uint32_t version = atomic_load_explicit(&prop->version, memory_order_relaxed);
        atomic_store_explicit(&prop->version, version | 1u, memory_order_relaxed);
        atomic_thread_fence(memory_order_release);
        prop->name[0] = '\0';
        atomic_store_explicit(&prop->version, (version | 1u) + 1u, memory_order_release);
    }
    writer_unlock();
}
