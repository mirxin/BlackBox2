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
#ifndef BOX_PRELOAD_PRELOAD_H
#define BOX_PRELOAD_PRELOAD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOX_PRELOAD_MODULE_COUNT 5

int box_preload_run(void);

bool box_preload_is_enabled(void);

// BOX_VPID is the only identity source in non-ART exec descendants.
#define BOX_PRELOAD_VPID_ENV_NAME "BOX_VPID"
#define BOX_PRELOAD_VPID_UNKNOWN (-1)

#ifdef __cplusplus
}
#endif

#endif
