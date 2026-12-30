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
#include "link/link.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "log.h"

void box_link_copy_truncated_span(char *destination, size_t size, const char *source,
                                 size_t source_length) {
    if (destination == NULL || size == 0) {
        return;
    }
    if (source == NULL) {
        destination[0] = '\0';
        return;
    }
    size_t length = source_length;
    if (length >= size) {
        length = size - 1;
    }
    memcpy(destination, source, length);
    destination[length] = '\0';
}

void box_link_copy_truncated(char *destination, size_t size, const char *source) {
    if (source == NULL) {
        box_link_copy_truncated_span(destination, size, NULL, 0);
        return;
    }
    box_link_copy_truncated_span(destination, size, source, strlen(source));
}

void box_link_client_info_init(box_link_client_info_t *info) {
    if (info == NULL) {
        return;
    }
    memset(info, 0, sizeof(*info));
    info->parent_vpid = BOX_LINK_ROOT_PARENT_VPID;
}

void box_link_remote_config_init(box_link_remote_config_t *config) {
    if (config == NULL) {
        return;
    }
    memset(config, 0, sizeof(*config));
}

void box_wire_writer_init(box_wire_writer_t *writer) {
    if (writer == NULL) {
        return;
    }
    writer->buffer.data = NULL;
    writer->buffer.size = 0;
    writer->buffer.capacity = 0;
    writer->buffer.failed = false;
}

void box_wire_writer_free(box_wire_writer_t *writer) {
    if (writer == NULL) {
        return;
    }
    box_buf_free(&writer->buffer);
}

void box_wire_write_i32(box_wire_writer_t *writer, int32_t value) {
    if (writer == NULL) {
        return;
    }
    const uint32_t bits = (uint32_t)value;
    const uint8_t raw[4] = {
            (uint8_t)(bits & 0xFF),
            (uint8_t)((bits >> 8) & 0xFF),
            (uint8_t)((bits >> 16) & 0xFF),
            (uint8_t)((bits >> 24) & 0xFF),
    };
    (void)box_buf_append(&writer->buffer, raw, sizeof(raw));
}

void box_wire_write_string(box_wire_writer_t *writer, const char *value) {
    if (writer == NULL) {
        return;
    }
    if (value == NULL) {
        box_wire_write_i32(writer, -1);
        return;
    }
    box_wire_write_string_span(writer, value, strlen(value));
}

void box_wire_write_string_span(box_wire_writer_t *writer, const char *value, size_t length) {
    if (writer == NULL) {
        return;
    }
    if (value == NULL) {
        box_wire_write_i32(writer, -1);
        return;
    }
    if (length > (size_t)INT32_MAX) {
        writer->buffer.failed = true;
        return;
    }
    box_wire_write_i32(writer, (int32_t)length);
    if (value != NULL && length > 0) {
        (void)box_buf_append(&writer->buffer, value, length);
    }
}

void box_wire_write_strings(box_wire_writer_t *writer, const box_name_list_t *values) {
    if (writer == NULL) {
        return;
    }
    const size_t count = values == NULL ? 0 : values->count;
    if (count > (size_t)INT32_MAX) {
        writer->buffer.failed = true;
        return;
    }
    box_wire_write_i32(writer, (int32_t)count);
    for (size_t i = 0; i < count; ++i) {
        const char *value = box_name_list_at(values, i);
        if (value == NULL) {
            box_wire_write_i32(writer, -1);
            continue;
        }
        box_wire_write_string_span(writer, value, strlen(value));
    }
}

void box_wire_write_bytes(box_wire_writer_t *writer, const uint8_t *data, size_t size) {
    if (writer == NULL) {
        return;
    }
    if (data == NULL && size > 0) {
        writer->buffer.failed = true;
        return;
    }
    if (size > (size_t)INT32_MAX) {
        writer->buffer.failed = true;
        return;
    }
    box_wire_write_i32(writer, (int32_t)size);
    if (data != NULL && size > 0) {
        (void)box_buf_append(&writer->buffer, data, size);
    }
}

void box_wire_write_buf(box_wire_writer_t *writer, const box_buf_t *value) {
    if (writer == NULL) {
        return;
    }
    const uint8_t *data = value != NULL ? value->data : NULL;
    const size_t size = value != NULL ? value->size : 0;
    box_wire_write_bytes(writer, data, size);
}

void box_wire_write_client_info(box_wire_writer_t *writer,
                                const box_link_client_info_t *info) {
    if (writer == NULL || info == NULL) {
        return;
    }
    box_wire_write_i32(writer, info->pid);
    box_wire_write_i32(writer, info->vpid);
    box_wire_write_i32(writer, info->parent_vpid);
    box_wire_write_i32(writer, info->vuid);
    box_wire_write_i32(writer, info->user_id);
    box_wire_write_string(writer, info->package_name);
    box_wire_write_string(writer, info->process_name);
}

void box_wire_write_remote_config(box_wire_writer_t *writer,
                                  const box_link_remote_config_t *config) {
    if (writer == NULL || config == NULL) {
        return;
    }
    box_wire_write_i32(writer, config->user_id);
    box_wire_write_i32(writer, config->vpid);
    box_wire_write_string(writer, config->package_name);
    box_wire_write_string(writer, config->internal_prefix);
    box_wire_write_string(writer, config->external_prefix);
    box_wire_write_string(writer, config->host_package);
}

void box_wire_write_library_sets(box_wire_writer_t *writer,
                                 const box_config_library_sets_t *sets) {
    if (writer == NULL) {
        return;
    }
    int32_t mask = 0;
    if (sets != NULL) {
        if (sets->has_hidden) {
            mask |= BOX_LINK_LIBRARY_SET_HIDDEN;
        }
        if (sets->has_self) {
            mask |= BOX_LINK_LIBRARY_SET_SELF;
        }
        if (sets->has_shim) {
            mask |= BOX_LINK_LIBRARY_SET_SHIM;
        }
        if (sets->has_directories) {
            mask |= BOX_LINK_LIBRARY_SET_DIRECTORIES;
        }
    }
    box_wire_write_i32(writer, mask);
    if (sets == NULL) {
        return;
    }
    if (sets->has_hidden) {
        box_wire_write_strings(writer, &sets->hidden);
    }
    if (sets->has_self) {
        box_wire_write_strings(writer, &sets->self);
    }
    if (sets->has_shim) {
        box_wire_write_strings(writer, &sets->shim);
    }
    if (sets->has_directories) {
        box_wire_write_strings(writer, &sets->directories);
    }
}

void box_wire_write_code(box_wire_writer_t *writer, uint32_t value) {
    box_wire_write_i32(writer, (int32_t)value);
}

box_buf_t *box_wire_writer_data(box_wire_writer_t *writer) {
    return writer != NULL ? &writer->buffer : NULL;
}

void box_wire_reader_init(box_wire_reader_t *reader, const uint8_t *data, size_t size) {
    if (reader == NULL) {
        return;
    }
    reader->data = data;
    reader->size = size;
    reader->position = 0;
    reader->ok = true;
}

bool box_wire_reader_ok(const box_wire_reader_t *reader) {
    return reader != NULL && reader->ok;
}

static const uint8_t k_wire_empty_byte = 0;

static bool wire_fail(box_wire_reader_t *reader) {
    if (reader != NULL) {
        reader->ok = false;
    }
    return false;
}

static bool wire_take(box_wire_reader_t *reader, size_t length, const uint8_t **out) {
    if (reader == NULL || out == NULL) {
        return false;
    }
    if (!reader->ok) {
        return false;
    }
    if (length == 0) {
        *out = reader->data != NULL ? reader->data + reader->position : &k_wire_empty_byte;
        return true;
    }
    if (length > reader->size - reader->position) {
        return wire_fail(reader);
    }
    *out = reader->data + reader->position;
    reader->position += length;
    return true;
}

bool box_wire_read_i32(box_wire_reader_t *reader, int32_t *out) {
    const uint8_t *raw = NULL;
    if (out == NULL || !wire_take(reader, 4, &raw)) {
        return false;
    }
    const uint32_t bits = (uint32_t)raw[0] | ((uint32_t)raw[1] << 8) |
                          ((uint32_t)raw[2] << 16) | ((uint32_t)raw[3] << 24);
    *out = (int32_t)bits;
    return true;
}

static bool wire_read_string_span(box_wire_reader_t *reader, size_t capacity,
                                  const char **out_text, size_t *out_length) {
    int32_t length = 0;
    if (out_text == NULL || out_length == NULL || !box_wire_read_i32(reader, &length)) {
        return false;
    }
    *out_text = "";
    *out_length = 0;
    if (length < 0) {
        return true;
    }
    if ((size_t)length > capacity) {
        return wire_fail(reader);
    }
    const uint8_t *raw = NULL;
    if (!wire_take(reader, (size_t)length, &raw)) {
        return false;
    }
    *out_text = raw != NULL ? (const char *)raw : "";
    *out_length = (size_t)length;
    return true;
}

bool box_wire_read_string_into(box_wire_reader_t *reader, char *out, size_t capacity) {
    if (out == NULL) {
        return wire_fail(reader);
    }
    const char *text = NULL;
    size_t length = 0;
    if (!wire_read_string_span(reader, BOX_LINK_MAX_WIRE_STRING, &text, &length)) {
        return false;
    }
    box_link_copy_truncated_span(out, capacity, text, length);
    return true;
}

bool box_wire_read_string(box_wire_reader_t *reader, box_buf_t *out, size_t capacity) {
    if (out == NULL) {
        return false;
    }
    const char *text = NULL;
    size_t length = 0;
    if (!wire_read_string_span(reader, capacity, &text, &length)) {
        return false;
    }
    box_buf_reset(out);
    if (length > 0 && !box_buf_append(out, text, length)) {
        return false;
    }
    return true;
}

bool box_wire_read_strings(box_wire_reader_t *reader, box_name_list_t *out, size_t max_count,
                           size_t max_length) {
    int32_t count = 0;
    if (out == NULL || !box_wire_read_i32(reader, &count)) {
        return false;
    }
    if (count < 0) {
        box_name_list_clear(out);
        return true;
    }
    if ((size_t)count > max_count) {
        return wire_fail(reader);
    }
    if (count == 0) {
        box_name_list_clear(out);
        return true;
    }
    if (!box_name_list_acquire(out, (size_t)count, max_length + 1)) {
        return wire_fail(reader);
    }
    box_name_list_clear(out);
    for (int32_t i = 0; i < count; ++i) {
        const char *text = NULL;
        size_t length = 0;
        if (!wire_read_string_span(reader, max_length, &text, &length)) {
            return false;
        }
        if (!box_name_list_push_span(out, text, length)) {
            return wire_fail(reader);
        }
    }
    return true;
}

bool box_wire_read_bytes(box_wire_reader_t *reader, box_buf_t *out, size_t max_size) {
    int32_t length = 0;
    if (out == NULL || !box_wire_read_i32(reader, &length)) {
        return false;
    }
    if (length <= 0) {
        box_buf_reset(out);
        return length == 0 || box_wire_reader_ok(reader);
    }
    if ((size_t)length > max_size) {
        return wire_fail(reader);
    }
    const uint8_t *raw = NULL;
    if (!wire_take(reader, (size_t)length, &raw)) {
        return false;
    }
    box_buf_reset(out);
    return box_buf_append(out, raw, (size_t)length);
}

bool box_wire_read_client_info(box_wire_reader_t *reader, box_link_client_info_t *info) {
    if (info == NULL) {
        return wire_fail(reader);
    }
    return box_wire_read_i32(reader, &info->pid) && box_wire_read_i32(reader, &info->vpid) &&
           box_wire_read_i32(reader, &info->parent_vpid) &&
           box_wire_read_i32(reader, &info->vuid) && box_wire_read_i32(reader, &info->user_id) &&
           box_wire_read_string_into(reader, info->package_name, sizeof(info->package_name)) &&
           box_wire_read_string_into(reader, info->process_name, sizeof(info->process_name));
}

bool box_wire_read_remote_config(box_wire_reader_t *reader,
                                 box_link_remote_config_t *config) {
    if (config == NULL) {
        return wire_fail(reader);
    }
    return box_wire_read_i32(reader, &config->user_id) &&
           box_wire_read_i32(reader, &config->vpid) &&
           box_wire_read_string_into(reader, config->package_name,
                                     sizeof(config->package_name)) &&
           box_wire_read_string_into(reader, config->internal_prefix,
                                     sizeof(config->internal_prefix)) &&
           box_wire_read_string_into(reader, config->external_prefix,
                                     sizeof(config->external_prefix)) &&
           box_wire_read_string_into(reader, config->host_package,
                                     sizeof(config->host_package));
}

bool box_wire_read_library_sets(box_wire_reader_t *reader, box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return wire_fail(reader);
    }
    int32_t mask = 0;
    if (!box_wire_read_i32(reader, &mask)) {
        return false;
    }
    sets->has_hidden = (mask & BOX_LINK_LIBRARY_SET_HIDDEN) != 0;
    sets->has_self = (mask & BOX_LINK_LIBRARY_SET_SELF) != 0;
    sets->has_shim = (mask & BOX_LINK_LIBRARY_SET_SHIM) != 0;
    sets->has_directories = (mask & BOX_LINK_LIBRARY_SET_DIRECTORIES) != 0;

    if ((sets->has_hidden &&
         !box_wire_read_strings(reader, &sets->hidden, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                BOX_LINK_MAX_LIBRARY_NAME)) ||
        (sets->has_self &&
         !box_wire_read_strings(reader, &sets->self, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                BOX_LINK_MAX_LIBRARY_NAME)) ||
        (sets->has_shim &&
         !box_wire_read_strings(reader, &sets->shim, BOX_LINK_MAX_HIDDEN_LIBRARIES,
                                BOX_LINK_MAX_LIBRARY_NAME)) ||
        (sets->has_directories &&
         !box_wire_read_strings(reader, &sets->directories, BOX_LINK_MAX_OWNED_DIRECTORIES,
                                BOX_LINK_MAX_DIRECTORY_LENGTH))) {
        return wire_fail(reader);
    }
    return box_wire_reader_ok(reader);
}

bool box_wire_read_code(box_wire_reader_t *reader, uint32_t *out) {
    int32_t value = 0;
    if (out == NULL || !box_wire_read_i32(reader, &value)) {
        return false;
    }
    *out = (uint32_t)value;
    return true;
}

static const size_t k_max_message = BOX_LINK_MAX_PAYLOAD + 4096;
static const size_t k_header_size = 8;
static const char *const k_address_prefix = "blackbox.link.";
static const int k_default_timeout_ms = 800;
#define LINK_MAX_RECV_FDS 4

typedef struct link_pending {
    int32_t id;
    bool done;
    bool ok;
    box_buf_t body;
} link_pending_t;

typedef struct link_connection {
    int fd;
    int32_t peer_pid;
    int32_t peer_uid;
    box_link_dispatch_t dispatch;
    box_link_peer_gone_t gone;

    pthread_mutex_t write_mutex;
    // Lock order: write_mutex -> mutex. Never hold mutex while writing to the socket.
    pthread_mutex_t mutex;
    pthread_cond_t cv;
    link_pending_t **pending;
    size_t pending_count;
    size_t pending_capacity;
    int32_t next_id;
    atomic_bool closed;
    bool reader_started;
    _Atomic int32_t refs;
} link_connection_t;

static _Thread_local link_connection_t *g_reader_connection = NULL;

static void link_connection_destroy(link_connection_t *conn);
static void *read_loop(void *argument);

static void retain_connection(link_connection_t *conn) {
    if (conn != NULL) {
        atomic_fetch_add_explicit(&conn->refs, 1, memory_order_relaxed);
    }
}

static void release_connection(link_connection_t *conn) {
    if (conn != NULL && atomic_fetch_sub_explicit(&conn->refs, 1, memory_order_acq_rel) == 1) {
        link_connection_destroy(conn);
    }
}

static int64_t now_ms(void) {
    struct timespec ts;
    memset(&ts, 0, sizeof(ts));
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void make_abs_timeout(struct timespec *out, int64_t remaining_ms) {
    struct timespec base;
    clock_gettime(CLOCK_MONOTONIC, &base);
    int64_t seconds = remaining_ms / 1000;
    int64_t nanos = (remaining_ms % 1000) * 1000000;
    out->tv_sec = base.tv_sec + (time_t)seconds;
    out->tv_nsec = base.tv_nsec + (long)nanos;
    if (out->tv_nsec >= 1000000000L) {
        out->tv_nsec -= 1000000000L;
        out->tv_sec += 1;
    }
}

static link_connection_t *link_connection_create(void) {
    link_connection_t *conn = (link_connection_t *)calloc(1, sizeof(link_connection_t));
    if (conn == NULL) {
        return NULL;
    }
    conn->fd = -1;
    conn->peer_pid = -1;
    conn->peer_uid = -1;
    conn->next_id = 1;
    atomic_store_explicit(&conn->closed, false, memory_order_relaxed);
    atomic_store_explicit(&conn->refs, 1, memory_order_relaxed);
    pthread_mutex_init(&conn->write_mutex, NULL);
    pthread_mutex_init(&conn->mutex, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&conn->cv, &attr);
    pthread_condattr_destroy(&attr);
    return conn;
}

static void link_connection_destroy(link_connection_t *conn) {
    if (conn->fd >= 0) {
        close(conn->fd);
        conn->fd = -1;
    }
    free(conn->pending);
    conn->pending = NULL;
    conn->pending_count = 0;
    conn->pending_capacity = 0;
    pthread_cond_destroy(&conn->cv);
    pthread_mutex_destroy(&conn->mutex);
    pthread_mutex_destroy(&conn->write_mutex);
    free(conn);
}

static socklen_t make_address(int32_t uid, struct sockaddr_un *addr) {
    char name[64];
    const int length = snprintf(name, sizeof(name), "%s%d", k_address_prefix, uid);
    if (length <= 0 || (size_t)length >= sizeof(name)) {
        return 0;
    }
    memset(addr, 0, sizeof(*addr));
    addr->sun_family = AF_UNIX;
    addr->sun_path[0] = '\0';
    memcpy(addr->sun_path + 1, name, (size_t)length);
    return (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 + length);
}

static int create_socket(int type) {
    const int fd = socket(AF_UNIX, type | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    struct timeval timeout;
    memset(&timeout, 0, sizeof(timeout));
    timeout.tv_sec = 0;
    timeout.tv_usec = 800 * 1000;
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
    return fd;
}

static bool write_all(int fd, const uint8_t *data, size_t size, int attach_fd) {
    if (fd < 0 || (data == NULL && size > 0)) {
        return false;
    }
    struct iovec iov;
    memset(&iov, 0, sizeof(iov));
    iov.iov_base = (void *)(uintptr_t)data;
    iov.iov_len = size;

    union {
        struct cmsghdr align;
        char data[CMSG_SPACE(sizeof(int))];
    } control;
    memset(&control, 0, sizeof(control));

    struct msghdr message;
    memset(&message, 0, sizeof(message));
    message.msg_iov = &iov;
    message.msg_iovlen = 1;
    if (attach_fd >= 0) {
        message.msg_control = control.data;
        message.msg_controllen = sizeof(control.data);
        struct cmsghdr *cmsg = CMSG_FIRSTHDR(&message);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(cmsg), &attach_fd, sizeof(int));
    }

    while (true) {
        const ssize_t result = sendmsg(fd, &message, MSG_NOSIGNAL);
        if (result < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        return (size_t)result == size;
    }
}

static void build_message(uint32_t code, int32_t request_id, const uint8_t *body,
                          size_t body_size, box_buf_t *out) {
    box_buf_reset(out);
    box_wire_writer_t header;
    box_wire_writer_init(&header);
    box_wire_write_code(&header, code);
    box_wire_write_i32(&header, request_id);
    box_buf_t *head = box_wire_writer_data(&header);
    if (head == NULL || head->failed ||
        !box_buf_append(out, head->data, head->size) ||
        (body_size > 0 && !box_buf_append(out, body, body_size))) {
        out->failed = true;
    }
    box_wire_writer_free(&header);
}

static bool pending_push_locked(link_connection_t *conn, link_pending_t *pending) {
    if (conn->pending_count == conn->pending_capacity) {
        size_t next = conn->pending_capacity == 0 ? 8 : conn->pending_capacity * 2;
        if (next <= conn->pending_capacity || next > SIZE_MAX / sizeof(*conn->pending)) {
            return false;
        }
        link_pending_t **slots =
                (link_pending_t **)realloc(conn->pending, next * sizeof(*slots));
        if (slots == NULL) {
            LOGW("link-sock: out of memory growing the pending list");
            return false;
        }
        conn->pending = slots;
        conn->pending_capacity = next;
    }
    conn->pending[conn->pending_count++] = pending;
    return true;
}

static void pending_remove_locked(link_connection_t *conn, link_pending_t *pending) {
    for (size_t i = 0; i < conn->pending_count; ++i) {
        if (conn->pending[i] != pending) {
            continue;
        }
        if (i + 1 < conn->pending_count) {
            memmove(conn->pending + i, conn->pending + i + 1,
                    (conn->pending_count - i - 1) * sizeof(*conn->pending));
        }
        --conn->pending_count;
        return;
    }
}

static void complete_locked(link_connection_t *conn, int32_t request_id, const uint8_t *body,
                            size_t size) {
    for (size_t i = 0; i < conn->pending_count; ++i) {
        link_pending_t *pending = conn->pending[i];
        if (pending->id != request_id) {
            continue;
        }
        box_buf_reset(&pending->body);
        bool ok = true;
        if (size > 0) {
            ok = box_buf_append(&pending->body, body, size);
        }
        pending->ok = ok;
        pending->done = true;
        pending_remove_locked(conn, pending);
        pthread_cond_broadcast(&conn->cv);
        return;
    }
}

static void fail_all_locked(link_connection_t *conn) {
    for (size_t i = 0; i < conn->pending_count; ++i) {
        conn->pending[i]->done = true;
        conn->pending[i]->ok = false;
    }
    conn->pending_count = 0;
    pthread_cond_broadcast(&conn->cv);
}

static void close_connection(link_connection_t *conn) {
    bool has_reader = false;
    int fd = -1;
    pthread_mutex_lock(&conn->write_mutex);
    pthread_mutex_lock(&conn->mutex);
    if (atomic_load_explicit(&conn->closed, memory_order_acquire)) {
        pthread_mutex_unlock(&conn->mutex);
        pthread_mutex_unlock(&conn->write_mutex);
        return;
    }
    atomic_store_explicit(&conn->closed, true, memory_order_release);
    fail_all_locked(conn);
    has_reader = conn->reader_started;
    fd = conn->fd;
    if (!has_reader) {
        conn->fd = -1;
    }
    pthread_mutex_unlock(&conn->mutex);
    pthread_mutex_unlock(&conn->write_mutex);

    if (fd >= 0) {
        if (has_reader) {
            shutdown(fd, SHUT_RDWR);
        } else {
            close(fd);
        }
    }
    box_link_peer_gone_t gone = conn->gone;
    if (gone != NULL) {
        gone(conn->peer_pid);
    }
}

static bool start_reader(link_connection_t *conn) {
    pthread_t thread;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 128 * 1024);

    retain_connection(conn);
    pthread_mutex_lock(&conn->mutex);
    if (atomic_load_explicit(&conn->closed, memory_order_acquire)) {
        pthread_mutex_unlock(&conn->mutex);
        release_connection(conn);
        return false;
    }
    conn->reader_started = true;
    pthread_mutex_unlock(&conn->mutex);

    const int result = pthread_create(&thread, &attr, &read_loop, conn);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        pthread_mutex_lock(&conn->mutex);
        conn->reader_started = false;
        int fd = -1;
        if (atomic_load_explicit(&conn->closed, memory_order_acquire)) {
            fd = conn->fd;
            conn->fd = -1;
        }
        pthread_mutex_unlock(&conn->mutex);
        if (fd >= 0) {
            close(fd);
        }
        release_connection(conn);
        LOGW("link-sock: unable to create the reader thread (%d)", result);
        return false;
    }
    return true;
}

static void release_pending_fd(int fd) {
    if (fd >= 0) {
        close(fd);
    }
}

static int take_received_fds(struct msghdr *message, bool *truncated) {
    int first = -1;
    if (truncated != NULL) {
        *truncated = (message->msg_flags & MSG_CTRUNC) != 0;
    }
    for (struct cmsghdr *cmsg = CMSG_FIRSTHDR(message); cmsg != NULL;
         cmsg = CMSG_NXTHDR(message, cmsg)) {
        if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS) {
            continue;
        }
        if (cmsg->cmsg_len < CMSG_LEN(sizeof(int))) {
            continue;
        }
        const size_t count = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (size_t i = 0; i < count; ++i) {
            int received = -1;
            memcpy(&received, CMSG_DATA(cmsg) + i * sizeof(int), sizeof(int));
            if (received < 0) {
                continue;
            }
            fcntl(received, F_SETFD, FD_CLOEXEC);
            if (first < 0) {
                first = received;
            } else {
                close(received);
            }
        }
    }
    return first;
}

static void *read_loop(void *argument) {
    link_connection_t *conn = (link_connection_t *)argument;
    g_reader_connection = conn;
    uint8_t *buffer = (uint8_t *)malloc(k_max_message);
    if (buffer == NULL) {
        LOGW("link-sock: unable to allocate the reader buffer");
        goto finish;
    }

    while (true) {
        if (atomic_load_explicit(&conn->closed, memory_order_acquire)) {
            break;
        }

        struct pollfd pfd;
        memset(&pfd, 0, sizeof(pfd));
        pfd.fd = conn->fd;
        pfd.events = POLLIN;
        const int ready = poll(&pfd, 1, 500);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            continue;
        }
        if (atomic_load_explicit(&conn->closed, memory_order_acquire)) {
            break;
        }

        struct iovec iov;
        memset(&iov, 0, sizeof(iov));
        iov.iov_base = buffer;
        iov.iov_len = k_max_message;
        union {
            struct cmsghdr align;
            char data[CMSG_SPACE(sizeof(int) * LINK_MAX_RECV_FDS)];
        } control;
        memset(&control, 0, sizeof(control));
        struct msghdr message;
        memset(&message, 0, sizeof(message));
        message.msg_iov = &iov;
        message.msg_iovlen = 1;
        message.msg_control = control.data;
        message.msg_controllen = sizeof(control.data);

        const ssize_t size = recvmsg(conn->fd, &message, MSG_CMSG_CLOEXEC);
        if (size < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        bool control_truncated = false;
        int attached_fd = take_received_fds(&message, &control_truncated);
        if (size == 0) {
            release_pending_fd(attached_fd);
            break;
        }
        if ((message.msg_flags & MSG_TRUNC) != 0 || control_truncated) {
            LOGW("link-sock: dropped a truncated message (%zd bytes) from pid %d", size,
                 conn->peer_pid);
            release_pending_fd(attached_fd);
            continue;
        }
        if ((size_t)size < k_header_size) {
            release_pending_fd(attached_fd);
            continue;
        }

        box_wire_reader_t reader;
        box_wire_reader_init(&reader, buffer, (size_t)size);
        uint32_t code = 0;
        int32_t request_id = 0;
        if (!box_wire_read_code(&reader, &code) || !box_wire_read_i32(&reader, &request_id)) {
            release_pending_fd(attached_fd);
            continue;
        }

        if (code == BOX_LINK_SOCK_REPLY_CODE) {
            release_pending_fd(attached_fd);
            pthread_mutex_lock(&conn->mutex);
            complete_locked(conn, request_id, buffer + k_header_size,
                            (size_t)size - k_header_size);
            pthread_mutex_unlock(&conn->mutex);
            continue;
        }

        box_buf_t reply = BOX_BUF_INIT;
        box_link_dispatch_t handler = conn->dispatch;
        const bool handled =
                handler != NULL &&
                handler(conn->peer_pid, code, buffer + k_header_size,
                        (size_t)size - k_header_size, attached_fd, &reply);
        if (!handled) {
            release_pending_fd(attached_fd);
            box_buf_reset(&reply);
            box_wire_writer_t error;
            box_wire_writer_init(&error);
            box_wire_write_i32(&error, BOX_LINK_ERR_REMOTE);
            box_buf_t *payload = box_wire_writer_data(&error);
            box_buf_reset(&reply);
            if (payload != NULL && payload->size > 0) {
                (void)box_buf_append(&reply, payload->data, payload->size);
            }
            box_wire_writer_free(&error);
        }

        pthread_mutex_lock(&conn->write_mutex);
        if (atomic_load_explicit(&conn->closed, memory_order_acquire)) {
            pthread_mutex_unlock(&conn->write_mutex);
            box_buf_free(&reply);
            break;
        }
        box_buf_t out = BOX_BUF_INIT;
        build_message(BOX_LINK_SOCK_REPLY_CODE, request_id, reply.data, reply.size, &out);
        bool written = false;
        if (!out.failed) {
            written = write_all(conn->fd, out.data, out.size, -1);
        }
        box_buf_free(&out);
        pthread_mutex_unlock(&conn->write_mutex);
        box_buf_free(&reply);
        if (!written) {
            break;
        }
    }

finish:
    g_reader_connection = NULL;
    free(buffer);
    close_connection(conn);
    pthread_mutex_lock(&conn->mutex);
    const int fd = conn->fd;
    conn->fd = -1;
    pthread_mutex_unlock(&conn->mutex);
    if (fd >= 0) {
        close(fd);
    }
    release_connection(conn);
    return NULL;
}

static bool request(link_connection_t *conn, uint32_t code, const uint8_t *body,
                    size_t body_size, box_buf_t *reply, int timeout_ms, int attach_fd) {
    if (conn == NULL || (body == NULL && body_size > 0) ||
        body_size > k_max_message - k_header_size) {
        return false;
    }
    if (g_reader_connection == conn) {
        return false;
    }

    link_pending_t pending;
    memset(&pending, 0, sizeof(pending));

    pthread_mutex_lock(&conn->mutex);
    if (atomic_load_explicit(&conn->closed, memory_order_acquire)) {
        pthread_mutex_unlock(&conn->mutex);
        return false;
    }
    pending.id = conn->next_id;
    conn->next_id = conn->next_id >= INT32_MAX ? 1 : conn->next_id + 1;
    if (!pending_push_locked(conn, &pending)) {
        pthread_mutex_unlock(&conn->mutex);
        return false;
    }
    pthread_mutex_unlock(&conn->mutex);

    box_buf_t message = BOX_BUF_INIT;
    build_message(code, pending.id, body, body_size, &message);
    bool sent = false;
    if (!message.failed) {
        pthread_mutex_lock(&conn->write_mutex);
        if (!atomic_load_explicit(&conn->closed, memory_order_acquire)) {
            sent = write_all(conn->fd, message.data, message.size, attach_fd);
        }
        pthread_mutex_unlock(&conn->write_mutex);
    }
    box_buf_free(&message);

    if (!sent) {
        pthread_mutex_lock(&conn->mutex);
        pending_remove_locked(conn, &pending);
        pthread_mutex_unlock(&conn->mutex);
        box_buf_free(&pending.body);
        return false;
    }

    const int64_t deadline =
            now_ms() + (timeout_ms > 0 ? timeout_ms : k_default_timeout_ms);
    bool timed_out = false;
    pthread_mutex_lock(&conn->mutex);
    while (!pending.done) {
        const int64_t remaining = deadline - now_ms();
        if (remaining <= 0) {
            pending_remove_locked(conn, &pending);
            timed_out = true;
            break;
        }
        struct timespec abstime;
        make_abs_timeout(&abstime, remaining);
        pthread_cond_timedwait(&conn->cv, &conn->mutex, &abstime);
    }
    const bool ok = pending.done && pending.ok;
    pthread_mutex_unlock(&conn->mutex);

    if (timed_out) {
        LOGW("link-sock: request %u to pid %d timed out", code, conn->peer_pid);
        box_buf_free(&pending.body);
        return false;
    }
    if (!ok) {
        box_buf_free(&pending.body);
        return false;
    }
    if (reply != NULL) {
        box_buf_move(reply, &pending.body);
    } else {
        box_buf_free(&pending.body);
    }
    return true;
}

typedef struct link_client_state {
    pthread_mutex_t mutex;
    pthread_cond_t cv;
    link_connection_t *connection;
    box_link_client_info_t seed;
    bool report_as_child;
    box_link_dispatch_t dispatch;
    box_link_registered_t on_registered;
    bool running;
    bool connected;
    bool first_config_ready;
    bool renegotiate;
    bool thread_started;
    pthread_t thread;
    bool forked;
} link_client_state_t;

static _Atomic(link_client_state_t *) g_client_state_slot = NULL;
static _Atomic int32_t g_client_state_pid = 0;
static _Atomic int32_t g_client_state_reset_pid = 0;
static _Atomic bool g_atfork_registered = false;

static bool start_client_thread(link_client_state_t *state);

static link_client_state_t *client_state_create(void) {
    link_client_state_t *state = (link_client_state_t *)calloc(1, sizeof(link_client_state_t));
    if (state == NULL) {
        return NULL;
    }
    pthread_mutex_init(&state->mutex, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&state->cv, &attr);
    pthread_condattr_destroy(&attr);
    box_link_client_info_init(&state->seed);
    return state;
}

static void client_state_destroy(link_client_state_t *state) {
    if (state == NULL) {
        return;
    }
    pthread_cond_destroy(&state->cv);
    pthread_mutex_destroy(&state->mutex);
    free(state);
}

static void reset_client_state_after_fork(int32_t pid) {
    int32_t previous = atomic_load_explicit(&g_client_state_reset_pid, memory_order_acquire);
    if (previous == pid) {
        return;
    }
    if (!atomic_compare_exchange_strong_explicit(&g_client_state_reset_pid, &previous, pid,
                                                memory_order_acq_rel, memory_order_acquire)) {
        while (atomic_load_explicit(&g_client_state_reset_pid, memory_order_acquire) != pid) {
            sched_yield();
        }
        return;
    }

    link_client_state_t *old = atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
    link_client_state_t *fresh = client_state_create();
    if (fresh == NULL) {
        LOGW("link-sock: out of memory rebuilding the client state after fork");
        atomic_store_explicit(&g_client_state_slot, NULL, memory_order_release);
        atomic_store_explicit(&g_client_state_pid, pid, memory_order_release);
        atomic_store_explicit(&g_client_state_reset_pid, pid, memory_order_release);
        return;
    }
    if (old != NULL) {
        fresh->seed = old->seed;
        fresh->seed.pid = pid;
        fresh->report_as_child = true;
        fresh->dispatch = old->dispatch;
        fresh->on_registered = old->on_registered;
        fresh->running = old->running;
        fresh->first_config_ready = false;
        link_connection_t *inherited = old->connection;
        if (inherited != NULL && inherited->fd >= 0) {
            close(inherited->fd);
            inherited->fd = -1;
        }
    }
    atomic_store_explicit(&g_client_state_slot, fresh, memory_order_release);
    atomic_store_explicit(&g_client_state_pid, pid, memory_order_release);
    atomic_store_explicit(&g_client_state_reset_pid, pid, memory_order_release);

    if (fresh->running) {
        (void)start_client_thread(fresh);
    }
}

static link_client_state_t *client_state(void) {
    const int32_t pid = (int32_t)getpid();
    if (atomic_load_explicit(&g_client_state_pid, memory_order_acquire) != pid) {
        reset_client_state_after_fork(pid);
    }
    link_client_state_t *state =
            atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
    if (state == NULL) {
        link_client_state_t *fresh = client_state_create();
        if (fresh == NULL) {
            return NULL;
        }
        link_client_state_t *expected = NULL;
        if (!atomic_compare_exchange_strong_explicit(&g_client_state_slot, &expected, fresh,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire)) {
            client_state_destroy(fresh);
            state = atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
        } else {
            state = fresh;
        }
    }
    return state;
}

static link_connection_t *client_connect(int32_t uid, int timeout_ms) {
    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    const socklen_t address_length = make_address(uid, &address);
    if (address_length == 0) {
        return NULL;
    }

    const int fd = create_socket(SOCK_SEQPACKET);
    if (fd < 0) {
        return NULL;
    }

    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        close(fd);
        return NULL;
    }
    const int result = connect(fd, (struct sockaddr *)&address, address_length);
    if (result < 0 && errno == EINPROGRESS) {
        struct pollfd pfd;
        memset(&pfd, 0, sizeof(pfd));
        pfd.fd = fd;
        pfd.events = POLLOUT;
        int ready = 0;
        do {
            ready = poll(&pfd, 1, timeout_ms);
        } while (ready < 0 && errno == EINTR);
        if (ready <= 0) {
            close(fd);
            return NULL;
        }
        int error = 0;
        socklen_t length = sizeof(error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 || error != 0) {
            close(fd);
            return NULL;
        }
    } else if (result < 0) {
        close(fd);
        return NULL;
    }

    struct ucred credentials;
    memset(&credentials, 0, sizeof(credentials));
    socklen_t credential_length = sizeof(credentials);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &credential_length) != 0 ||
        credentials.uid != getuid()) {
        close(fd);
        return NULL;
    }
    if (fcntl(fd, F_SETFL, flags) != 0) {
        close(fd);
        return NULL;
    }

    link_connection_t *conn = link_connection_create();
    if (conn == NULL) {
        close(fd);
        return NULL;
    }
    conn->fd = fd;
    conn->peer_pid = (int32_t)credentials.pid;
    conn->peer_uid = (int32_t)credentials.uid;
    return conn;
}

typedef enum link_register_result {
    LINK_REGISTER_OK,
    LINK_REGISTER_REJECTED,
    LINK_REGISTER_FAILED,
} link_register_result_t;

static link_register_result_t client_register(link_connection_t *conn,
                                              const box_link_client_info_t *seed,
                                              bool report_as_child,
                                              box_link_client_info_t *identity,
                                              box_link_remote_config_t *config,
                                              box_config_library_sets_t *sets) {
    box_wire_writer_t writer;
    box_wire_writer_init(&writer);
    box_wire_write_i32(&writer, BOX_LINK_PROTOCOL_VERSION);
    box_wire_write_i32(&writer, seed->vpid);
    box_wire_write_i32(&writer, report_as_child ? 1 : 0);

    box_buf_t *wire = box_wire_writer_data(&writer);
    if (wire == NULL || wire->failed) {
        box_wire_writer_free(&writer);
        return LINK_REGISTER_FAILED;
    }

    box_buf_t reply = BOX_BUF_INIT;
    if (!request(conn, BOX_LINK_SOCK_REGISTER, wire->data, wire->size, &reply,
                 k_default_timeout_ms, -1)) {
        box_wire_writer_free(&writer);
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    box_wire_writer_free(&writer);

    box_wire_reader_t reader;
    box_wire_reader_init(&reader, reply.data, reply.size);
    int32_t result = BOX_LINK_ERR_REMOTE;
    if (!box_wire_read_i32(&reader, &result)) {
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    if (result == BOX_LINK_ERR_PERMISSION) {
        box_buf_free(&reply);
        return LINK_REGISTER_REJECTED;
    }
    if (result != BOX_LINK_OK) {
        LOGW("link-sock: registration rejected (result=%d)", result);
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }

    box_link_client_info_t loaded_info;
    box_link_client_info_init(&loaded_info);
    int32_t has_sets = 0;
    box_link_remote_config_t loaded_config;
    box_link_remote_config_init(&loaded_config);
    if (!box_wire_read_client_info(&reader, &loaded_info) ||
        !box_wire_read_i32(&reader, &has_sets) ||
        !box_wire_read_remote_config(&reader, &loaded_config)) {
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    box_config_library_sets_t loaded_sets;
    box_config_library_sets_init(&loaded_sets);
    if (has_sets != 0 && !box_wire_read_library_sets(&reader, &loaded_sets)) {
        box_config_library_sets_free(&loaded_sets);
        box_buf_free(&reply);
        return LINK_REGISTER_FAILED;
    }
    box_buf_free(&reply);

    if (sets != NULL) {
        box_config_library_sets_free(sets);
        *sets = loaded_sets;
        memset(&loaded_sets, 0, sizeof(loaded_sets));
    } else {
        box_config_library_sets_free(&loaded_sets);
    }
    if (identity != NULL) {
        *identity = loaded_info;
    }
    if (config != NULL) {
        *config = loaded_config;
    }
    return LINK_REGISTER_OK;
}

static void *client_loop(void *argument) {
    link_client_state_t *state = (link_client_state_t *)argument;
    int backoff_ms = 200;

    pthread_mutex_lock(&state->mutex);
    bool forked = state->forked;
    state->forked = false;
    pthread_mutex_unlock(&state->mutex);
    if (forked) {
        usleep(150 * 1000);
    }

    while (true) {
        bool running = false;
        pthread_mutex_lock(&state->mutex);
        running = state->running;
        pthread_mutex_unlock(&state->mutex);
        if (!running) {
            break;
        }

        const int32_t uid = (int32_t)getuid();
        link_connection_t *conn = client_connect(uid, 300);
        if (conn == NULL) {
            for (int slept = 0; slept < backoff_ms; slept += 50) {
                pthread_mutex_lock(&state->mutex);
                running = state->running;
                pthread_mutex_unlock(&state->mutex);
                if (!running) {
                    return NULL;
                }
                usleep(50 * 1000);
            }
            backoff_ms = backoff_ms * 2 < 5000 ? backoff_ms * 2 : 5000;
            continue;
        }

        box_link_client_info_t seed;
        bool report_as_child = false;
        box_link_registered_t on_registered = NULL;
        pthread_mutex_lock(&state->mutex);
        conn->dispatch = state->dispatch;
        seed = state->seed;
        report_as_child = state->report_as_child;
        on_registered = state->on_registered;
        pthread_mutex_unlock(&state->mutex);

        if (!start_reader(conn)) {
            close_connection(conn);
            release_connection(conn);
            continue;
        }

        box_link_client_info_t identity;
        box_link_client_info_init(&identity);
        box_link_remote_config_t config;
        box_link_remote_config_init(&config);
        box_config_library_sets_t sets;
        box_config_library_sets_init(&sets);
        const link_register_result_t registered =
                client_register(conn, &seed, report_as_child, &identity, &config, &sets);
        if (registered != LINK_REGISTER_OK) {
            box_config_library_sets_free(&sets);
            close_connection(conn);
            release_connection(conn);
            usleep(backoff_ms * 1000);
            backoff_ms = backoff_ms * 2 < 2000 ? backoff_ms * 2 : 2000;
            continue;
        }
        backoff_ms = 200;

        pthread_mutex_lock(&state->mutex);
        state->connected = true;
        state->connection = conn;
        state->report_as_child = false;
        state->seed.vpid = identity.vpid;
        state->seed.parent_vpid = identity.parent_vpid;
        pthread_mutex_unlock(&state->mutex);
        conn = NULL;
        pthread_cond_broadcast(&state->cv);

        if (on_registered != NULL) {
            on_registered(&identity, &config, &sets);
        }
        pthread_mutex_lock(&state->mutex);
        state->first_config_ready = true;
        pthread_mutex_unlock(&state->mutex);
        pthread_cond_broadcast(&state->cv);

        while (true) {
            usleep(100 * 1000);
            pthread_mutex_lock(&state->mutex);
            running = state->running;
            if (!running) {
                if (state->connection != NULL) {
                    close_connection(state->connection);
                    release_connection(state->connection);
                    state->connection = NULL;
                }
                state->connected = false;
                pthread_mutex_unlock(&state->mutex);
                box_config_library_sets_free(&sets);
                return NULL;
            }
            if (state->renegotiate) {
                state->renegotiate = false;
                if (state->connection != NULL) {
                    close_connection(state->connection);
                    release_connection(state->connection);
                    state->connection = NULL;
                }
                pthread_mutex_unlock(&state->mutex);
                break;
            }
            if (state->connection == NULL ||
                atomic_load_explicit(&state->connection->closed, memory_order_acquire)) {
                pthread_mutex_unlock(&state->mutex);
                break;
            }
            pthread_mutex_unlock(&state->mutex);
        }

        pthread_mutex_lock(&state->mutex);
        state->connected = false;
        if (state->connection != NULL) {
            close_connection(state->connection);
            release_connection(state->connection);
            state->connection = NULL;
        }
        pthread_mutex_unlock(&state->mutex);
        box_config_library_sets_free(&sets);
        usleep(200 * 1000);
    }

    pthread_mutex_lock(&state->mutex);
    state->connected = false;
    if (state->connection != NULL) {
        close_connection(state->connection);
        release_connection(state->connection);
        state->connection = NULL;
    }
    pthread_mutex_unlock(&state->mutex);
    return NULL;
}

typedef struct link_peer {
    link_connection_t *connection;
} link_peer_t;

typedef struct link_server_state {
    pthread_mutex_t mutex;
    pthread_cond_t stop_cv;
    int listen_fd;
    int wake_read;
    int wake_write;
    int32_t uid;
    box_link_dispatch_t dispatch;
    box_link_peer_gone_t gone;
    bool running;
    bool stopping;
    bool thread_started;
    pthread_t thread;
    link_peer_t **peers;
    size_t peer_count;
    size_t peer_capacity;
} link_server_state_t;

static link_server_state_t g_server_state;
static pthread_once_t g_server_state_once = PTHREAD_ONCE_INIT;

static void link_server_state_init(void) {
    pthread_mutex_init(&g_server_state.mutex, NULL);
    pthread_cond_init(&g_server_state.stop_cv, NULL);
    g_server_state.listen_fd = -1;
    g_server_state.wake_read = -1;
    g_server_state.wake_write = -1;
    g_server_state.uid = -1;
    g_server_state.dispatch = NULL;
    g_server_state.gone = NULL;
    g_server_state.running = false;
    g_server_state.stopping = false;
    g_server_state.thread_started = false;
    g_server_state.thread = (pthread_t)0;
    g_server_state.peers = NULL;
    g_server_state.peer_count = 0;
    g_server_state.peer_capacity = 0;
}

static link_server_state_t *server_state(void) {
    pthread_once(&g_server_state_once, &link_server_state_init);
    return &g_server_state;
}

static bool peer_credentials(int fd, int32_t *pid, int32_t *uid) {
    struct ucred credentials;
    memset(&credentials, 0, sizeof(credentials));
    socklen_t length = sizeof(credentials);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) != 0) {
        return false;
    }
    if (pid != NULL) {
        *pid = credentials.pid;
    }
    if (uid != NULL) {
        *uid = (int32_t)credentials.uid;
    }
    return true;
}

static bool peer_push_locked(link_server_state_t *state, link_peer_t *peer) {
    if (state->peer_count >= (size_t)BOX_LINK_MAX_REGISTERED_CLIENTS) {
        return false;
    }
    if (state->peer_count == state->peer_capacity) {
        size_t next = state->peer_capacity == 0 ? 8 : state->peer_capacity * 2;
        if (next <= state->peer_capacity || next > SIZE_MAX / sizeof(*state->peers)) {
            return false;
        }
        link_peer_t **slots = (link_peer_t **)realloc(state->peers, next * sizeof(*slots));
        if (slots == NULL) {
            LOGW("link-sock: out of memory growing the peer list");
            return false;
        }
        state->peers = slots;
        state->peer_capacity = next;
    }
    state->peers[state->peer_count++] = peer;
    return true;
}

static void server_peer_gone(int32_t pid) {
    link_server_state_t *state = server_state();
    pthread_mutex_lock(&state->mutex);
    for (size_t i = 0; i < state->peer_count; ++i) {
        link_peer_t *peer = state->peers[i];
        if (peer->connection == NULL || peer->connection->peer_pid != pid ||
            !atomic_load_explicit(&peer->connection->closed, memory_order_acquire)) {
            continue;
        }
        link_connection_t *connection = peer->connection;
        peer->connection = NULL;
        if (i + 1 < state->peer_count) {
            memmove(state->peers + i, state->peers + i + 1,
                    (state->peer_count - i - 1) * sizeof(*state->peers));
        }
        --state->peer_count;
        free(peer);
        release_connection(connection);
        break;
    }
    box_link_peer_gone_t gone = state->gone;
    pthread_mutex_unlock(&state->mutex);
    if (gone != NULL) {
        gone(pid);
    }
}

static void *accept_loop(void *argument) {
    link_server_state_t *state = (link_server_state_t *)argument;
    while (true) {
        int listen_fd = -1;
        int wake_read = -1;
        int32_t uid = -1;
        box_link_dispatch_t dispatch = NULL;
        pthread_mutex_lock(&state->mutex);
        if (!state->running || state->listen_fd < 0) {
            pthread_mutex_unlock(&state->mutex);
            break;
        }
        listen_fd = state->listen_fd;
        wake_read = state->wake_read;
        uid = state->uid;
        dispatch = state->dispatch;
        pthread_mutex_unlock(&state->mutex);

        struct pollfd pfds[2];
        memset(pfds, 0, sizeof(pfds));
        pfds[0].fd = listen_fd;
        pfds[0].events = POLLIN;
        pfds[1].fd = wake_read;
        pfds[1].events = POLLIN;
        const nfds_t count = wake_read >= 0 ? 2 : 1;
        const int ready = poll(pfds, count, 500);
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (ready == 0) {
            continue;
        }
        if (count == 2 && pfds[1].revents != 0) {
            char drain[32];
            while (read(wake_read, drain, sizeof(drain)) > 0) {
            }
            pthread_mutex_lock(&state->mutex);
            const bool running = state->running;
            pthread_mutex_unlock(&state->mutex);
            if (!running) {
                break;
            }
            continue;
        }
        if ((pfds[0].revents & POLLIN) == 0) {
            if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                break;
            }
            continue;
        }

        const int fd = accept4(listen_fd, NULL, NULL, SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == ECONNABORTED) {
                continue;
            }
            if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM) {
                usleep(50 * 1000);
                continue;
            }
            if (errno == EBADF || errno == EINVAL) {
                break;
            }
            continue;
        }

        struct timeval timeout;
        memset(&timeout, 0, sizeof(timeout));
        timeout.tv_sec = 0;
        timeout.tv_usec = 800 * 1000;
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));

        int32_t peer_pid = -1;
        int32_t peer_uid = -1;
        if (!peer_credentials(fd, &peer_pid, &peer_uid)) {
            close(fd);
            continue;
        }
        if (peer_uid != uid) {
            LOGW("link-sock: rejected a connection from uid %d", peer_uid);
            close(fd);
            continue;
        }

        link_peer_t *peer = (link_peer_t *)calloc(1, sizeof(link_peer_t));
        link_connection_t *connection = link_connection_create();
        if (peer == NULL || connection == NULL) {
            free(peer);
            if (connection != NULL) {
                release_connection(connection);
            }
            close(fd);
            continue;
        }
        peer->connection = connection;
        connection->fd = fd;
        connection->peer_pid = peer_pid;
        connection->peer_uid = peer_uid;
        connection->dispatch = dispatch;
        connection->gone = &server_peer_gone;

        pthread_mutex_lock(&state->mutex);
        const bool pushed = peer_push_locked(state, peer);
        pthread_mutex_unlock(&state->mutex);
        if (!pushed) {
            free(peer);
            release_connection(connection);
            close(fd);
            continue;
        }
        if (!start_reader(connection)) {
            retain_connection(connection);
            close_connection(connection);
            release_connection(connection);
        }
    }
    return NULL;
}

static bool start_client_thread(link_client_state_t *state) {
    pthread_mutex_lock(&state->mutex);
    if (state->thread_started) {
        pthread_mutex_unlock(&state->mutex);
        return true;
    }
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    const int result = pthread_create(&state->thread, &attr, &client_loop, state);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        LOGW("link-sock: unable to create the client thread (%d)", result);
        state->running = false;
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    state->thread_started = true;
    pthread_mutex_unlock(&state->mutex);
    return true;
}

static link_connection_t *find_connection(int32_t pid) {
    link_server_state_t *state = server_state();
    link_connection_t *found = NULL;
    pthread_mutex_lock(&state->mutex);
    for (size_t i = 0; i < state->peer_count; ++i) {
        link_peer_t *peer = state->peers[i];
        if (peer->connection != NULL && peer->connection->peer_pid == pid &&
            !atomic_load_explicit(&peer->connection->closed, memory_order_acquire)) {
            retain_connection(peer->connection);
            found = peer->connection;
            break;
        }
    }
    pthread_mutex_unlock(&state->mutex);
    return found;
}

static void merge_identity(box_link_client_info_t *destination,
                           const box_link_client_info_t *source) {
    if (source->pid > 0) {
        destination->pid = source->pid;
    }
    if (source->vpid >= 0) {
        destination->vpid = source->vpid;
    }
    if (source->parent_vpid >= 0) {
        destination->parent_vpid = source->parent_vpid;
    }
    if (source->vuid > 0) {
        destination->vuid = source->vuid;
    }
    if (source->user_id != 0) {
        destination->user_id = source->user_id;
    }
    if (source->package_name[0] != '\0') {
        box_link_copy_truncated(destination->package_name, sizeof(destination->package_name),
                                source->package_name);
    }
    if (source->process_name[0] != '\0') {
        box_link_copy_truncated(destination->process_name, sizeof(destination->process_name),
                                source->process_name);
    }
}

static void on_fork_child(void) {
    const int32_t pid = (int32_t)getpid();
    link_client_state_t *old =
            atomic_load_explicit(&g_client_state_slot, memory_order_acquire);
    if (old == NULL) {
        return;
    }
    link_client_state_t *fresh = client_state_create();
    if (fresh == NULL) {
        return;
    }
    fresh->seed = old->seed;
    fresh->seed.pid = pid;
    fresh->report_as_child = true;
    fresh->dispatch = old->dispatch;
    fresh->on_registered = old->on_registered;
    fresh->running = old->running;
    fresh->forked = true;
    fresh->first_config_ready = false;
    link_connection_t *inherited = old->connection;
    if (inherited != NULL && inherited->fd >= 0) {
        close(inherited->fd);
        inherited->fd = -1;
    }
    atomic_store_explicit(&g_client_state_slot, fresh, memory_order_release);
    atomic_store_explicit(&g_client_state_pid, pid, memory_order_release);
    atomic_store_explicit(&g_client_state_reset_pid, pid, memory_order_release);
    if (fresh->running) {
        (void)start_client_thread(fresh);
    }
}

static void ensure_atfork_registered(void) {
    bool expected = false;
    if (!atomic_compare_exchange_strong_explicit(&g_atfork_registered, &expected, true,
                                                memory_order_acq_rel, memory_order_acquire)) {
        return;
    }
    pthread_atfork(NULL, NULL, &on_fork_child);
}

static link_connection_t *current_connection(void) {
    link_client_state_t *state = client_state();
    if (state == NULL) {
        return NULL;
    }
    link_connection_t *connection = NULL;
    pthread_mutex_lock(&state->mutex);
    if (state->connection != NULL &&
        !atomic_load_explicit(&state->connection->closed, memory_order_acquire)) {
        retain_connection(state->connection);
        connection = state->connection;
    }
    pthread_mutex_unlock(&state->mutex);
    return connection;
}

bool box_link_client_start(const box_link_client_info_t *seed, bool report_as_child,
                          box_link_dispatch_t dispatch, box_link_registered_t on_registered) {
    if (seed == NULL) {
        return false;
    }
    ensure_atfork_registered();
    link_client_state_t *state = client_state();
    if (state == NULL) {
        LOGW("link-sock: unable to allocate the client state");
        return false;
    }
    bool bailed = false;
    pthread_mutex_lock(&state->mutex);
    const int32_t previous_vpid = state->seed.vpid;
    merge_identity(&state->seed, seed);
    if (state->seed.vpid != previous_vpid) {
        state->first_config_ready = false;
    }
    state->dispatch = dispatch;
    state->on_registered = on_registered;
    state->report_as_child = report_as_child;
    state->running = true;
    if (state->thread_started) {
        if (state->connected) {
            state->renegotiate = true;
            pthread_cond_broadcast(&state->cv);
        }
        bailed = true;
    }
    pthread_mutex_unlock(&state->mutex);
    if (bailed) {
        return true;
    }

    return start_client_thread(state);
}

bool box_link_client_connected(void) {
    link_client_state_t *state = client_state();
    if (state == NULL) {
        return false;
    }
    bool connected = false;
    pthread_mutex_lock(&state->mutex);
    connected = state->connected && state->connection != NULL &&
                !atomic_load_explicit(&state->connection->closed, memory_order_acquire);
    pthread_mutex_unlock(&state->mutex);
    return connected;
}

bool box_link_client_wait_for_first_config(int timeout_ms) {
    link_client_state_t *state = client_state();
    if (state == NULL) {
        return false;
    }
    bool ready = false;
    pthread_mutex_lock(&state->mutex);
    if (state->first_config_ready) {
        pthread_mutex_unlock(&state->mutex);
        return true;
    }
    if (timeout_ms <= 0) {
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    const int64_t deadline = now_ms() + timeout_ms;
    while (!state->first_config_ready) {
        const int64_t remaining = deadline - now_ms();
        if (remaining <= 0) {
            break;
        }
        struct timespec abstime;
        make_abs_timeout(&abstime, remaining);
        pthread_cond_timedwait(&state->cv, &state->mutex, &abstime);
    }
    ready = state->first_config_ready;
    pthread_mutex_unlock(&state->mutex);
    return ready;
}

bool box_link_client_request(uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms) {
    link_connection_t *connection = current_connection();
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, -1);
    release_connection(connection);
    return result;
}

bool box_link_client_send_fd(uint32_t code, const uint8_t *body, size_t body_size, int fd,
                            box_buf_t *reply, int timeout_ms) {
    if (fd < 0) {
        return false;
    }
    link_connection_t *connection = current_connection();
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, fd);
    release_connection(connection);
    return result;
}

bool box_link_server_start(uint32_t uid, box_link_dispatch_t dispatch) {
    link_server_state_t *state = server_state();
    pthread_mutex_lock(&state->mutex);
    while (state->stopping) {
        pthread_cond_wait(&state->stop_cv, &state->mutex);
    }
    if (state->listen_fd >= 0) {
        state->dispatch = dispatch;
        pthread_mutex_unlock(&state->mutex);
        return true;
    }
    if (dispatch == NULL) {
        pthread_mutex_unlock(&state->mutex);
        return false;
    }

    struct sockaddr_un address;
    memset(&address, 0, sizeof(address));
    const socklen_t address_length = make_address((int32_t)uid, &address);
    if (address_length == 0) {
        pthread_mutex_unlock(&state->mutex);
        return false;
    }

    const int fd = create_socket(SOCK_SEQPACKET);
    if (fd < 0) {
        LOGW("link-sock: unable to create the listening socket (%d)", errno);
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    if (bind(fd, (struct sockaddr *)&address, address_length) != 0) {
        LOGW("link-sock: unable to bind the abstract address (%d)", errno);
        close(fd);
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    if (listen(fd, 64) != 0) {
        LOGW("link-sock: unable to listen (%d)", errno);
        close(fd);
        pthread_mutex_unlock(&state->mutex);
        return false;
    }
    int wake[2] = {-1, -1};
    if (pipe2(wake, O_CLOEXEC | O_NONBLOCK) != 0) {
        LOGW("link-sock: unable to create the wake pipe (%d)", errno);
        close(fd);
        pthread_mutex_unlock(&state->mutex);
        return false;
    }

    state->listen_fd = fd;
    state->wake_read = wake[0];
    state->wake_write = wake[1];
    state->uid = (int32_t)uid;
    state->dispatch = dispatch;
    state->running = true;
    state->thread_started = false;

    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 128 * 1024);
    const int result = pthread_create(&state->thread, &attr, &accept_loop, state);
    pthread_attr_destroy(&attr);
    if (result != 0) {
        LOGW("link-sock: unable to create the accept thread (%d)", result);
        state->running = false;
        state->listen_fd = -1;
        state->wake_read = -1;
        state->wake_write = -1;
        state->uid = -1;
        pthread_mutex_unlock(&state->mutex);
        close(fd);
        close(wake[0]);
        close(wake[1]);
        return false;
    }
    state->thread_started = true;
    pthread_mutex_unlock(&state->mutex);
    LOGI("link-sock: listening on the abstract namespace (uid=%u)", uid);
    return true;
}

void box_link_server_stop(void) {
    link_server_state_t *state = server_state();
    pthread_mutex_lock(&state->mutex);
    if (state->stopping) {
        while (state->stopping) {
            pthread_cond_wait(&state->stop_cv, &state->mutex);
        }
        pthread_mutex_unlock(&state->mutex);
        return;
    }
    state->stopping = true;
    state->running = false;
    const int wake_write = state->wake_write;
    const bool started = state->thread_started;
    const pthread_t thread = state->thread;
    if (started && wake_write >= 0) {
        const char byte = 1;
        (void)write(wake_write, &byte, 1);
    }
    pthread_mutex_unlock(&state->mutex);

    if (started) {
        pthread_join(thread, NULL);
    }

    pthread_mutex_lock(&state->mutex);
    const int listen_fd = state->listen_fd;
    const int wake_read = state->wake_read;
    const int wake_write_fd = state->wake_write;
    link_peer_t **peers = state->peers;
    const size_t peer_count = state->peer_count;
    state->listen_fd = -1;
    state->wake_read = -1;
    state->wake_write = -1;
    state->thread_started = false;
    state->uid = -1;
    state->peers = NULL;
    state->peer_count = 0;
    state->peer_capacity = 0;
    state->stopping = false;
    pthread_cond_broadcast(&state->stop_cv);
    pthread_mutex_unlock(&state->mutex);

    if (listen_fd >= 0) {
        close(listen_fd);
    }
    if (wake_read >= 0) {
        close(wake_read);
    }
    if (wake_write_fd >= 0) {
        close(wake_write_fd);
    }
    for (size_t i = 0; i < peer_count; ++i) {
        link_peer_t *peer = peers[i];
        link_connection_t *connection = peer->connection;
        free(peer);
        if (connection != NULL) {
            close_connection(connection);
            release_connection(connection);
        }
    }
    free(peers);
}

void box_link_server_set_peer_gone(box_link_peer_gone_t callback) {
    link_server_state_t *state = server_state();
    pthread_mutex_lock(&state->mutex);
    state->gone = callback;
    pthread_mutex_unlock(&state->mutex);
}

bool box_link_server_has_peer(int32_t pid) {
    link_connection_t *connection = find_connection(pid);
    if (connection == NULL) {
        return false;
    }
    release_connection(connection);
    return true;
}

bool box_link_server_request(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            box_buf_t *reply, int timeout_ms) {
    link_connection_t *connection = find_connection(pid);
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, -1);
    release_connection(connection);
    return result;
}

bool box_link_server_send_fd(int32_t pid, uint32_t code, const uint8_t *body, size_t body_size,
                            int fd, box_buf_t *reply, int timeout_ms) {
    if (fd < 0) {
        return false;
    }
    link_connection_t *connection = find_connection(pid);
    if (connection == NULL) {
        return false;
    }
    const bool result = request(connection, code, body, body_size, reply, timeout_ms, fd);
    release_connection(connection);
    return result;
}
