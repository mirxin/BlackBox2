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
#ifndef BOX_CRC_H
#define BOX_CRC_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

#include "common/containers.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 磁盘侧为主：镜像文件内容等于活内存；仅当容器不可用时才反向伪装内存读取。 */
#define BOX_CRC_MAX_IMAGE_MODULES 64
#define BOX_CRC_MAX_IMAGE_RANGES 768
#define BOX_CRC_IMAGE_SLACK_BYTES 0

typedef struct box_crc_image_range {
    uintptr_t begin;
    uintptr_t end;
    uintptr_t file_offset;
    size_t file_size;
    size_t module;
    bool writable;
} box_crc_image_range_t;

typedef struct box_crc_image_module {
    char name[96];
    char path[PATH_MAX];
    uintptr_t base;
    size_t file_size;
    uint64_t dev;
    uint64_t ino;
} box_crc_image_module_t;

typedef struct box_crc_image_reader {
    int fd;
} box_crc_image_reader_t;

void box_crc_image_reader_init(box_crc_image_reader_t *reader);
void box_crc_image_reader_release(box_crc_image_reader_t *reader);
bool box_crc_image_reader_open(box_crc_image_reader_t *reader, size_t module_index);
bool box_crc_image_reader_read(box_crc_image_reader_t *reader, uint64_t offset, void *buffer,
                               size_t length);
bool box_crc_image_reader_is_open(const box_crc_image_reader_t *reader);
int box_crc_image_reader_native_fd(const box_crc_image_reader_t *reader);

size_t box_crc_prepare_images(void);
size_t box_crc_add_image_module(const char *path);
size_t box_crc_image_generation(void);

size_t box_crc_image_range_count(void);
size_t box_crc_image_module_count(void);

const box_crc_image_module_t *box_crc_image_module_at(size_t index);
bool box_crc_copy_image_module_path(size_t index, char *out, size_t capacity);
bool box_crc_copy_image_module(size_t index, box_crc_image_module_t *out);

bool box_crc_image_module_size_matches(uint64_t size, uint64_t slack);
bool box_crc_image_module_name_matches(const char *basename);

const box_crc_image_range_t *box_crc_image_ranges(size_t *count);
size_t box_crc_copy_image_ranges(box_crc_image_range_t *out, size_t capacity);

bool box_crc_read_image_bytes(size_t module_index, uint64_t offset, void *buffer,
                              size_t length);

size_t box_crc_find_image_module(const char *path);
size_t box_crc_find_image_module_by_identity(uint64_t dev, uint64_t ino);

bool box_crc_touches_image(uintptr_t address, size_t length);
void box_crc_sanitize_memory(uintptr_t address, void *buffer, size_t length);

const char *box_crc_refresh_image_file(size_t module_index);
size_t box_crc_prepare_image_files(void);
size_t box_crc_ready_image_file_count(void);
bool box_crc_image_container_active(size_t module_index);
bool box_crc_ensure_image_container(size_t module_index);
const char *box_crc_container_directory(void);
size_t box_crc_module_index_for_image_path(const char *path);

size_t box_crc_find_redirect_module(int dirfd, const char *path, int flags);

void box_crc_install_file_hooks(void);
bool box_crc_file_hooks_installed(void);

bool box_crc_install_svc_bridge(void);
bool box_crc_svc_bridge_installed(void);

void box_crc_install_view_filters(void);
bool box_crc_view_filters_installed(void);
bool box_crc_stat_from_module(size_t module_index, struct stat *info);
const char *box_crc_image_view_path(const char *path);

void box_crc_install_memory_hooks(void);
bool box_crc_memory_hooks_installed(void);
void box_crc_install_dynamic_hide(void);

void box_crc_preload_init(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_CRC_H
