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

#include "crc/crc.h"

#include "hook/hook.h"
#include "log.h"

static box_hook_once_t g_once = BOX_HOOK_ONCE_INIT;

void box_crc_preload_init(void) {
    if (!box_hook_once_begin(&g_once)) {
        return;
    }

    size_t ranges = box_crc_prepare_images();
    if (ranges == 0) {
        LOGW("crc: no PT_LOAD ranges indexed");
        box_hook_once_finish(&g_once);
        return;
    }

    /* 容器必须先就绪，memory hooks 的安装判据才成立。 */
    size_t containers = box_crc_prepare_image_files();
    LOGI("crc: %zu range(s), %zu image container(s)", ranges, containers);

    box_crc_install_dynamic_hide();
    box_crc_install_memory_hooks();
    box_crc_install_file_hooks();

    box_hook_once_finish(&g_once);
    LOGI("crc: init done (memory=%s file=%s)",
         box_crc_memory_hooks_installed() ? "on" : "off",
         box_crc_file_hooks_installed() ? "on" : "off");
}
