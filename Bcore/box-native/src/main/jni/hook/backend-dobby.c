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
#include "hook/backends.h"

#include <stdint.h>
#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

size_t box_hook_dobby_patch_size(const void *from, const void *to) {
    const uintptr_t from_addr = (uintptr_t) from;
    const uintptr_t to_addr = (uintptr_t) to;
    const uintptr_t distance = from_addr > to_addr ? from_addr - to_addr : to_addr - from_addr;
    const uintptr_t adrp_range = (uintptr_t) 1 << 32;
    return distance < adrp_range ? 12 : 16;
}

bool box_hook_dobby_has_room(const void *target, size_t patch_size) {
    if (target == NULL || patch_size == 0 ||
        (uintptr_t) target > UINTPTR_MAX - (patch_size - 1)) {
        return false;
    }
    xdl_info_t self;
    memset(&self, 0, sizeof(self));
    if (!box_xdl_address_info((void *) target, &self) || self.dli_saddr == NULL) {
        return false;
    }
    if (self.dli_saddr != target) {
        return false;
    }

    const char *last_byte = (const char *) target + patch_size - 1;
    xdl_info_t last;
    memset(&last, 0, sizeof(last));
    if (!box_xdl_address_info((void *) last_byte, &last) || last.dli_saddr == NULL) {
        return false;
    }
    return last.dli_saddr == self.dli_saddr;
}

box_hook_inline_outcome_t box_hook_dobby_install(const box_hook_install_t *request) {
    if (request->target == NULL) {
        LOGE("hook %s: symbol not found", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (request->replacement == NULL) {
        LOGE("hook %s: null replacement", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }

    const size_t patch_size =
            box_hook_dobby_patch_size(request->target, (const void *) request->replacement);
    if (!box_hook_dobby_has_room(request->target, patch_size)) {
        return BOX_HOOK_INLINE_FAILED;
    }

    dobby_dummy_func_t original = NULL;
    if (DobbyHook(request->target, request->replacement, &original) != 0) {
        return BOX_HOOK_INLINE_FAILED;
    }
    if (original == NULL) {
        DobbyDestroy(request->target);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (original == request->target) {
        DobbyDestroy(request->target);
        return BOX_HOOK_INLINE_HOOKED_BY_OTHER;
    }

    if (request->publish != NULL) {
        request->publish(original, request->context);
    }
    return BOX_HOOK_INLINE_INSTALLED;
}
