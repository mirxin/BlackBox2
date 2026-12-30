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
#ifndef BOX_BINDER_BINDER_PARCEL_H
#define BOX_BINDER_BINDER_PARCEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOX_BINDER_MAX_DESCRIPTOR 96
#define BOX_BINDER_ENVELOPE_SIZE 12
#define BOX_BINDER_HEADER_SIZE 16

typedef struct box_binder_transaction_header {
    int32_t strict_mode_policy;
    int32_t work_source_uid;
    uint32_t protocol;
    char descriptor[BOX_BINDER_MAX_DESCRIPTOR];
    size_t descriptor_chars;
    size_t args_offset;
} box_binder_transaction_header_t;

bool box_binder_parcel_resolve(void);
const uint8_t *box_binder_parcel_data(const void *parcel);
size_t box_binder_parcel_size(const void *parcel);
size_t box_binder_parcel_position(const void *parcel);
void box_binder_parcel_set_position(const void *parcel, size_t position);
bool box_binder_parse_header(const uint8_t *data, size_t size,
                             box_binder_transaction_header_t *out);

#ifdef __cplusplus
}
#endif

#endif
