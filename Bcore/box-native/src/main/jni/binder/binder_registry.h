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
#ifndef BOX_BINDER_BINDER_REGISTRY_H
#define BOX_BINDER_BINDER_REGISTRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "binder/binder_parcel.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Keep in sync with NativeBinderRegistry.INTERFACES length. */
#define BOX_BINDER_MAX_INTERFACES 128

typedef struct box_binder_interface {
    char descriptor[BOX_BINDER_MAX_DESCRIPTOR];
    void *java_token;
} box_binder_interface_t;

ptrdiff_t box_binder_registry_add(const char *descriptor, void *java_token);
const box_binder_interface_t *box_binder_registry_find(const char *descriptor);
size_t box_binder_registry_count(void);

#ifdef __cplusplus
}
#endif

#endif
