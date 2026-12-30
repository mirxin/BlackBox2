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
#ifndef BOX_LINK_LINK_H
#define BOX_LINK_LINK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "common/containers.h"
#include "config/config.h"

#ifdef __cplusplus
extern "C" {
#endif

// Protocol version. Bump whenever the wire layout or region layout changes.
#define BOX_LINK_PROTOCOL_VERSION 4

#define BOX_LINK_ROOT_PARENT_VPID (-1)

typedef enum box_link_sock_code {
    BOX_LINK_SOCK_REGISTER = 1,
    BOX_LINK_SOCK_REPLY = 0,
    BOX_LINK_SOCK_INVOKE = 4,
    BOX_LINK_SOCK_QUIT = 5,
    BOX_LINK_SOCK_SET_HIDDEN_LIBRARIES = 6,
    BOX_LINK_SOCK_SET_CLIENT_CONFIG = 7,
    BOX_LINK_SOCK_ATTACH_REGION = 8,
    BOX_LINK_SOCK_SET_LIBRARY_SETS = 9,
} box_link_sock_code_t;

typedef enum box_link_result_code {
    BOX_LINK_OK = 0,
    BOX_LINK_ERR_UNAVAILABLE = -1,
    BOX_LINK_ERR_BAD_ARGUMENT = -2,
    BOX_LINK_ERR_TOO_LARGE = -3,
    BOX_LINK_ERR_REMOTE = -4,
    BOX_LINK_ERR_PERMISSION = -5,
    BOX_LINK_ERR_VERSION = -6,
} box_link_result_code_t;

#define BOX_LINK_MAX_PROCESS_NAME 128
#define BOX_LINK_MAX_PACKAGE_NAME 256
#define BOX_LINK_MAX_PREFIX 512

#define BOX_LINK_LIBRARY_SET_HIDDEN (1 << 0)
#define BOX_LINK_LIBRARY_SET_SELF (1 << 1)
#define BOX_LINK_LIBRARY_SET_SHIM (1 << 2)
#define BOX_LINK_LIBRARY_SET_DIRECTORIES (1 << 3)

#define BOX_LINK_MAX_HIDDEN_LIBRARIES 64
#define BOX_LINK_MAX_OWNED_DIRECTORIES 16
#define BOX_LINK_MAX_DIRECTORY_LENGTH 512
#define BOX_LINK_MAX_LIBRARY_NAME 128
#define BOX_LINK_MAX_WIRE_STRING 1024
#define BOX_LINK_MAX_REGISTERED_CLIENTS 512

#define BOX_LINK_MAX_PAYLOAD (64 * 1024)

#define BOX_LINK_INLINE_LIMIT 1024

typedef struct box_link_client_info {
    int32_t pid;
    int32_t vpid;
    int32_t parent_vpid;
    int32_t vuid;
    int32_t user_id;
    char package_name[BOX_LINK_MAX_PACKAGE_NAME];
    char process_name[BOX_LINK_MAX_PROCESS_NAME];
} box_link_client_info_t;

typedef struct box_link_remote_config {
    int32_t user_id;
    int32_t vpid;
    char package_name[BOX_LINK_MAX_PACKAGE_NAME];
    char internal_prefix[BOX_LINK_MAX_PREFIX];
    char external_prefix[BOX_LINK_MAX_PREFIX];
    char host_package[BOX_LINK_MAX_PACKAGE_NAME];
} box_link_remote_config_t;

void box_link_copy_truncated_span(char *destination, size_t size, const char *source,
                                 size_t source_length);
void box_link_copy_truncated(char *destination, size_t size, const char *source);

void box_link_client_info_init(box_link_client_info_t *info);
void box_link_remote_config_init(box_link_remote_config_t *config);

typedef struct box_wire_writer {
    box_buf_t buffer;
} box_wire_writer_t;

void box_wire_writer_init(box_wire_writer_t *writer);
void box_wire_writer_free(box_wire_writer_t *writer);

void box_wire_write_i32(box_wire_writer_t *writer, int32_t value);
void box_wire_write_string(box_wire_writer_t *writer, const char *value);
void box_wire_write_string_span(box_wire_writer_t *writer, const char *value, size_t length);
void box_wire_write_strings(box_wire_writer_t *writer, const box_name_list_t *values);
void box_wire_write_bytes(box_wire_writer_t *writer, const uint8_t *data, size_t size);
void box_wire_write_buf(box_wire_writer_t *writer, const box_buf_t *value);
void box_wire_write_client_info(box_wire_writer_t *writer, const box_link_client_info_t *info);
void box_wire_write_remote_config(box_wire_writer_t *writer,
                                  const box_link_remote_config_t *config);
void box_wire_write_library_sets(box_wire_writer_t *writer,
                                 const box_config_library_sets_t *sets);
void box_wire_write_code(box_wire_writer_t *writer, uint32_t value);

box_buf_t *box_wire_writer_data(box_wire_writer_t *writer);

typedef struct box_wire_reader {
    const uint8_t *data;
    size_t size;
    size_t position;
    bool ok;
} box_wire_reader_t;

void box_wire_reader_init(box_wire_reader_t *reader, const uint8_t *data, size_t size);
bool box_wire_reader_ok(const box_wire_reader_t *reader);

bool box_wire_read_i32(box_wire_reader_t *reader, int32_t *out);
bool box_wire_read_string_into(box_wire_reader_t *reader, char *out, size_t capacity);
bool box_wire_read_string(box_wire_reader_t *reader, box_buf_t *out, size_t capacity);
bool box_wire_read_strings(box_wire_reader_t *reader, box_name_list_t *out, size_t max_count,
                           size_t max_length);
bool box_wire_read_bytes(box_wire_reader_t *reader, box_buf_t *out, size_t max_size);
bool box_wire_read_client_info(box_wire_reader_t *reader, box_link_client_info_t *info);
bool box_wire_read_remote_config(box_wire_reader_t *reader, box_link_remote_config_t *config);
bool box_wire_read_library_sets(box_wire_reader_t *reader, box_config_library_sets_t *sets);
bool box_wire_read_code(box_wire_reader_t *reader, uint32_t *out);

// SPSC region: the owner writes, the peer maps it read-only in intent but writable for tail.
// head/tail are free-running uint32 counters; index = value & (capacity - 1).
// Memory ordering: producer writes payload then store(head, release); consumer
// load(head, acquire) then reads; consumer store(tail, release); producer load(tail, acquire).
#define BOX_LINK_REGION_CAPACITY (256 * 1024)
#define BOX_LINK_REGION_HEADER_SIZE 4096
#define BOX_LINK_REGION_SIZE (BOX_LINK_REGION_HEADER_SIZE + BOX_LINK_REGION_CAPACITY)
#define BOX_LINK_REGION_MAX_RECORD (BOX_LINK_REGION_CAPACITY - 4)

typedef struct box_link_shm_region box_link_shm_region_t;

box_link_shm_region_t *box_link_shm_create(void);
box_link_shm_region_t *box_link_shm_attach(int fd);
void box_link_shm_destroy(box_link_shm_region_t *region);
int box_link_shm_fd_of(box_link_shm_region_t *region);
bool box_link_shm_write_record(box_link_shm_region_t *region, const uint8_t *data,
                               size_t size);
bool box_link_shm_read_record(box_link_shm_region_t *region, box_buf_t *out);

// Abstract namespace socket: \0blackbox.link.<uid>, SOCK_SEQPACKET.
#define BOX_LINK_SOCK_REPLY_CODE 0

typedef bool (*box_link_dispatch_t)(int32_t peer_pid, uint32_t code, const uint8_t *body,
                                   size_t size, int fd, box_buf_t *reply);

typedef void (*box_link_peer_gone_t)(int32_t peer_pid);

typedef void (*box_link_registered_t)(const box_link_client_info_t *info,
                                     const box_link_remote_config_t *config,
                                     const box_config_library_sets_t *library_sets);

// Never issue a synchronous request on a connection from its own reader thread.
bool box_link_client_start(const box_link_client_info_t *seed, bool report_as_child,
                          box_link_dispatch_t dispatch, box_link_registered_t on_registered);

bool box_link_client_wait_for_first_config(int timeout_ms);

bool box_link_client_connected(void);

bool box_link_client_request(uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms);

bool box_link_client_send_fd(uint32_t code, const uint8_t *body, size_t body_size, int fd,
                            box_buf_t *reply, int timeout_ms);

bool box_link_server_start(uint32_t uid, box_link_dispatch_t dispatch);
void box_link_server_stop(void);
void box_link_server_set_peer_gone(box_link_peer_gone_t callback);
bool box_link_server_has_peer(int32_t pid);

bool box_link_server_request(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms);

bool box_link_server_send_fd(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            int fd, box_buf_t *reply, int timeout_ms);

typedef bool (*box_link_handler_t)(const uint8_t *data, size_t size, box_buf_t *reply);

bool box_link_register_handler(int32_t function_id, box_link_handler_t handler);
bool box_link_dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                              box_buf_t *reply);

void box_link_preload_init(void);
bool box_link_set_vpid(int32_t vpid, bool wait_for_config);
bool box_link_client_invoke_service(int32_t function_id, const uint8_t *data, size_t size,
                                   box_buf_t *reply);

size_t box_link_set_hidden_libraries(const box_name_list_t *libraries);
size_t box_link_set_library_sets(const box_config_library_sets_t *sets);

#ifdef __cplusplus
}
#endif

#endif
