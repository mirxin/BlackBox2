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
#ifndef BOX_HOOK_LSPLT_BRIDGE_H
#define BOX_HOOK_LSPLT_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*box_lsplt_bridge_map_visitor_t)(dev_t dev, ino_t inode, uintptr_t start,
                                               uintptr_t end, unsigned perms,
                                               bool is_private, uint64_t offset,
                                               const char *path, void *context);

bool box_lsplt_bridge_scan_maps(box_lsplt_bridge_map_visitor_t visit, void *context);
bool box_lsplt_bridge_register_hook(dev_t dev, ino_t inode, const char *symbol,
                                    void *replacement);
bool box_lsplt_bridge_commit_hook(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HOOK_LSPLT_BRIDGE_H
