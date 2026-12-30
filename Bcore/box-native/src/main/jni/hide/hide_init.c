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

#include <limits.h>
#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

static void own_library_dir(char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return;
    }
    out[0] = '\0';

    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (!box_xdl_address_info((void *)(void (*)(void))&box_hide_preload_init, &info) ||
        info.dli_fname == NULL) {
        return;
    }

    const char *path = info.dli_fname;
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
        return;
    }
    const size_t length = (size_t)(slash - path) + 1;
    if (length >= capacity) {
        return;
    }
    memcpy(out, path, length);
    out[length] = '\0';
}

void box_hide_preload_init(void) {
    const int map_hooks = box_hide_install_map_hider();
    if (map_hooks > 0) {
        LOGI("hide preload: installed map hider with %d hooks", map_hooks);
    } else if (!box_hide_has_map_read_hook()) {
        LOGW("hide preload: map hider unavailable (0 hooks); maps stays unfiltered");
    }

    const int prop_hooks = box_hide_install_fake_prop_hooks();
    LOGI("hide preload: installed fake property hooks with %d hooks", prop_hooks);

    char directory[PATH_MAX];
    own_library_dir(directory, sizeof(directory));
    box_hide_install_phdr_hider(directory);
}
