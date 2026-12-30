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
#include "hook/hook.h"

#include <stdlib.h>
#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

static bool contains_address(void *const *addresses, size_t count, const void *target) {
    for (size_t i = 0; i < count; ++i) {
        if (addresses[i] == target) {
            return true;
        }
    }
    return false;
}

void box_hook_installer_init(box_hook_installer_t *installer, const char *library_name) {
    memset(installer, 0, sizeof(*installer));
    installer->library = library_name != NULL ? library_name : "libc.so";
    installer->system_library = box_xdl_is_system_library(installer->library);
    if (installer->system_library) {
        installer->handle = box_xdl_system_handle(installer->library);
    } else {
        installer->handle = box_xdl_open(installer->library, XDL_DEFAULT);
    }
    if (installer->handle == NULL) {
        LOGE("hook install: %s is not loaded in this process", installer->library);
    }
}

void box_hook_installer_close(box_hook_installer_t *installer) {
    (void) installer;
}

bool box_hook_installer_valid(const box_hook_installer_t *installer) {
    return installer->handle != NULL;
}

size_t box_hook_installer_installed_count(const box_hook_installer_t *installer) {
    return installer->installed_count;
}

static void *installer_resolve(box_hook_installer_t *installer, const char *name) {
    if (name == NULL || installer->handle == NULL) {
        return NULL;
    }
    void *target = box_xdl_sym_export(installer->handle, name, NULL);
    if (target == NULL && installer->system_library) {
        target = box_xdl_system_sym(name, NULL);
    }
    if (target == NULL) {
        return NULL;
    }
    const bool duplicate = contains_address(installer->seen, installer->seen_count, target);
    if (!box_hook_uses_plt() && duplicate) {
        return NULL;
    }
    if (!duplicate && installer->seen_count < BOX_HOOK_MAX_SEEN) {
        installer->seen[installer->seen_count++] = target;
    }
    return target;
}

static bool installer_install_one(box_hook_installer_t *installer,
                                  const box_hook_spec_t *spec, void *address) {
    box_hook_install_t request;
    request.symbol = spec->symbol;
    request.callee = installer->library;
    request.target = address;
    request.replacement = spec->replacement;
    request.publish = spec->publish;
    request.context = spec->context;
    request.force_inline = spec->force_inline;

    if (!box_hook_install_request(&request)) {
        return false;
    }
    ++installer->installed_count;
    return true;
}

bool box_hook_installer_hook(box_hook_installer_t *installer, const char *name,
                            dobby_dummy_func_t replacement, box_hook_slot_t *slot,
                            bool force_inline) {
    const box_hook_spec_t spec = box_hook_make_spec(name, replacement, slot, force_inline);
    return box_hook_installer_install(installer, &spec, 1) == 1;
}

size_t box_hook_installer_install(box_hook_installer_t *installer,
                                  const box_hook_spec_t *specs, size_t count) {
    if (!box_hook_installer_valid(installer) || specs == NULL || count == 0) {
        return 0;
    }
    box_hook_batch_begin();
    size_t installed_now = 0;
    for (size_t i = 0; i < count; ++i) {
        void *address = installer_resolve(installer, specs[i].symbol);
        if (address != NULL && installer_install_one(installer, &specs[i], address)) {
            ++installed_now;
        }
    }
    box_hook_batch_end();
    return installed_now;
}
