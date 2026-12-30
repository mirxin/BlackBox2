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

#include "hide/hide.h"

#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "hook/hook.h"
#include "log.h"

#define BOX_HIDE_MAX_TRACKED_FD (1 << 15)
#define BOX_HIDE_READ_CHUNK 16384
#define BOX_HIDE_VERIFY_MAX_BYTES (8u << 20)

typedef ssize_t (*box_hide_read_fn_t)(int, void *, size_t);
typedef int (*box_hide_close_fn_t)(int);
typedef off_t (*box_hide_lseek_fn_t)(int, off_t, int);

typedef struct box_hide_maps_stream {
    box_buf_t raw;
    box_buf_t out;
    box_buf_t line;

    bool eof;
    size_t kernel_position;
    bool position_valid;

    bool smaps;
    bool suppress_details;
    bool broken;
} box_hide_maps_stream_t;

static int g_ignored_marker;
static box_hide_maps_stream_t *const g_ignored =
        (box_hide_maps_stream_t *)(void *)&g_ignored_marker;

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_install_mutex = PTHREAD_MUTEX_INITIALIZER;

static _Atomic(box_hide_maps_stream_t *) *g_streams = NULL;
static int g_fd_capacity = 0;

static _Atomic bool g_installed = false;
static _Atomic bool g_cache_negative = false;

static box_hook_slot_t g_read = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_close = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_lseek = BOX_HOOK_SLOT_INIT;

static _Atomic(box_hide_maps_line_filter_t) g_line_filter = NULL;
static _Atomic(box_hide_read_sink_t) g_read_sink = NULL;
static _Atomic(box_hide_fd_close_sink_t) g_fd_close_sink = NULL;

static box_hide_read_fn_t real_read(void) {
    return (box_hide_read_fn_t)box_hook_slot_get(&g_read);
}

static box_hide_close_fn_t real_close(void) {
    return (box_hide_close_fn_t)box_hook_slot_get(&g_close);
}

static box_hide_lseek_fn_t real_lseek(void) {
    return (box_hide_lseek_fn_t)box_hook_slot_get(&g_lseek);
}

static bool buf_append(box_buf_t *buf, const void *data, size_t size) {
    if (box_buf_append(buf, data, size)) {
        return true;
    }
    buf->failed = false;
    return false;
}

static void buf_erase_front(box_buf_t *buf, size_t count) {
    if (buf == NULL || count == 0 || buf->size == 0) {
        return;
    }
    if (count >= buf->size) {
        buf->size = 0;
        return;
    }
    memmove(buf->data, buf->data + count, buf->size - count);
    buf->size -= count;
}

static inline bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

static bool is_vma_header(const uint8_t *line, size_t size) {
    size_t pos = 0;
    while (pos < size && is_hex_digit((char)line[pos])) {
        ++pos;
    }
    return pos > 0 && pos < size && line[pos] == '-';
}

static bool apply_line_filter(box_buf_t *line) {
    box_hide_maps_line_filter_t filter =
            atomic_load_explicit(&g_line_filter, memory_order_acquire);
    (void)box_buf_cstr(line);
    if (line->failed) {
        line->failed = false;
        return false;
    }
    if (filter != NULL && filter(line)) {
        return true;
    }

    const uint8_t *text = line->data;
    size_t end = line->size;
    if (text == NULL || end == 0) {
        return false;
    }
    while (end > 0 && (text[end - 1] == '\n' || text[end - 1] == '\r')) {
        --end;
    }
    size_t cursor = end;
    while (cursor > 0 && text[cursor - 1] != ' ') {
        --cursor;
    }
    if (cursor >= end || text[cursor] != '/') {
        return false;
    }
    const char *path = (const char *)text + cursor;
    char saved = path[end - cursor];
    ((char *)text)[end - cursor] = '\0';
    const bool hidden = box_hide_classhide_path(path);
    ((char *)text)[end - cursor] = saved;
    if (hidden) {
        line->size = 0;
    }
    return hidden;
}

static bool handle_smaps_line(box_hide_maps_stream_t *stream, const uint8_t *line,
                              size_t size) {
    if (!is_vma_header(line, size)) {
        if (!stream->suppress_details) {
            return buf_append(&stream->out, line, size);
        }
        return true;
    }

    box_buf_reset(&stream->line);
    if (!buf_append(&stream->line, line, size)) {
        return false;
    }
    if (apply_line_filter(&stream->line)) {
        if (stream->line.size == 0) {
            stream->suppress_details = true;
            return true;
        }
        stream->suppress_details = false;
        return buf_append(&stream->out, stream->line.data, stream->line.size);
    }

    stream->suppress_details = false;
    return buf_append(&stream->out, line, size);
}

static bool handle_line(box_hide_maps_stream_t *stream, const uint8_t *raw_line,
                        size_t size) {
    if (stream->smaps) {
        return handle_smaps_line(stream, raw_line, size);
    }
    box_buf_reset(&stream->line);
    if (!buf_append(&stream->line, raw_line, size)) {
        return false;
    }
    const bool filtered = apply_line_filter(&stream->line);
    if (filtered && stream->line.size == 0) {
        return true;
    }
    return buf_append(&stream->out, stream->line.data, stream->line.size);
}

static void mark_broken(box_hide_maps_stream_t *stream) {
    if (!stream->broken) {
        stream->broken = true;
        LOGW("map hider: maps conversion failed; this fd now passes through verbatim");
    }
}

static void handle_line_guarded(box_hide_maps_stream_t *stream, const uint8_t *raw_line,
                               size_t size) {
    if (stream->broken) {
        (void)buf_append(&stream->out, raw_line, size);
        return;
    }
    const size_t mark = stream->out.size;
    if (handle_line(stream, raw_line, size)) {
        return;
    }
    mark_broken(stream);
    stream->out.size = mark;
    stream->out.failed = false;
    (void)buf_append(&stream->out, raw_line, size);
}

static void process_lines(box_hide_maps_stream_t *stream, bool final) {
    if (stream->broken) {
        if (stream->raw.size != 0) {
            (void)buf_append(&stream->out, stream->raw.data, stream->raw.size);
            box_buf_reset(&stream->raw);
        }
        return;
    }

    size_t begin = 0;
    for (;;) {
        if (stream->raw.data == NULL || begin >= stream->raw.size) {
            break;
        }
        const uint8_t *found = (const uint8_t *)memchr(stream->raw.data + begin, '\n',
                                                      stream->raw.size - begin);
        if (found == NULL) {
            break;
        }
        const size_t newline = (size_t)(found - stream->raw.data);
        handle_line_guarded(stream, stream->raw.data + begin, newline - begin + 1);
        begin = newline + 1;
    }
    if (begin > 0) {
        buf_erase_front(&stream->raw, begin);
    }

    if (final && stream->raw.size != 0) {
        handle_line_guarded(stream, stream->raw.data, stream->raw.size);
        box_buf_reset(&stream->raw);
    }
}

typedef enum box_hide_maps_kind {
    BOX_HIDE_MAPS_KIND_NONE,
    BOX_HIDE_MAPS_KIND_MAPS,
    BOX_HIDE_MAPS_KIND_SMAPS,
} box_hide_maps_kind_t;

static box_hide_maps_kind_t maps_kind_of_path(const char *path) {
    static const char g_proc_prefix[] = "/proc/";
    if (path == NULL || strncmp(path, g_proc_prefix, sizeof(g_proc_prefix) - 1) != 0) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    const char *base = strrchr(path, '/');
    if (base == NULL) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    ++base;
    if (strcmp(base, "maps") == 0) {
        return BOX_HIDE_MAPS_KIND_MAPS;
    }
    if (strcmp(base, "smaps") == 0) {
        return BOX_HIDE_MAPS_KIND_SMAPS;
    }
    return BOX_HIDE_MAPS_KIND_NONE;
}

static bool path_is_self(const char *path) {
    static const char g_proc_prefix[] = "/proc/";
    if (path == NULL || strncmp(path, g_proc_prefix, sizeof(g_proc_prefix) - 1) != 0) {
        return false;
    }
    const char *begin = path + sizeof(g_proc_prefix) - 1;

    char pid_text[16];
    const int written = snprintf(pid_text, sizeof(pid_text), "%d", (int)getpid());
    if (written <= 0 || (size_t)written >= sizeof(pid_text)) {
        return false;
    }
    const size_t pid_length = (size_t)written;

    if (strncmp(begin, "self", 4) == 0) {
        const char next = begin[4];
        return next == '/' || next == '\0';
    }
    if (strncmp(begin, "thread-self", 11) == 0) {
        const char next = begin[11];
        return next == '/' || next == '\0';
    }
    if (strncmp(begin, pid_text, pid_length) == 0) {
        const char next = begin[pid_length];
        return next == '/' || next == '\0';
    }
    return false;
}

static box_hide_maps_kind_t classify_fd(int fd) {
    char link_path[64];
    const int written = snprintf(link_path, sizeof(link_path), "/proc/self/fd/%d", fd);
    if (written <= 0 || (size_t)written >= sizeof(link_path)) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }

    char target[PATH_MAX];
    const ssize_t length = sys_readlinkat(AT_FDCWD, link_path, target, sizeof(target) - 1);
    if (length <= 0) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    target[length] = '\0';
    const box_hide_maps_kind_t kind = maps_kind_of_path(target);
    if (kind == BOX_HIDE_MAPS_KIND_NONE || !path_is_self(target)) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    return kind;
}

static bool tracked_fd(int fd) {
    if (fd < 0 || !atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return false;
    }
    return g_streams != NULL && fd < g_fd_capacity;
}

static void free_stream(box_hide_maps_stream_t *stream) {
    if (stream == NULL) {
        return;
    }
    box_buf_free(&stream->raw);
    box_buf_free(&stream->out);
    box_buf_free(&stream->line);
    free(stream);
}

static void release_stream(int fd) {
    if (!tracked_fd(fd)) {
        return;
    }
    if (atomic_load_explicit(&g_streams[fd], memory_order_acquire) == NULL) {
        return;
    }

    box_hide_maps_stream_t *doomed = NULL;
    pthread_mutex_lock(&g_mutex);
    box_hide_maps_stream_t *stream = atomic_load_explicit(&g_streams[fd], memory_order_relaxed);
    if (stream != NULL) {
        atomic_store_explicit(&g_streams[fd], NULL, memory_order_release);
        if (stream != g_ignored) {
            doomed = stream;
        }
    }
    pthread_mutex_unlock(&g_mutex);

    free_stream(doomed);
}

static void reset_stream(int fd) {
    if (!tracked_fd(fd)) {
        return;
    }
    box_hide_maps_stream_t *stream =
            atomic_load_explicit(&g_streams[fd], memory_order_acquire);
    if (stream == NULL || stream == g_ignored) {
        return;
    }

    pthread_mutex_lock(&g_mutex);
    stream = atomic_load_explicit(&g_streams[fd], memory_order_relaxed);
    if (stream != NULL && stream != g_ignored) {
        box_buf_reset(&stream->raw);
        box_buf_reset(&stream->out);
        stream->eof = false;
        stream->suppress_details = false;
        stream->kernel_position = 0;
        stream->position_valid = false;
    }
    pthread_mutex_unlock(&g_mutex);
}

static box_hide_maps_stream_t *lookup_stream(int fd) {
    if (!tracked_fd(fd)) {
        return NULL;
    }

    box_hide_maps_stream_t *stream =
            atomic_load_explicit(&g_streams[fd], memory_order_acquire);
    if (stream == g_ignored) {
        return NULL;
    }
    if (stream != NULL) {
        return stream;
    }

    const box_hide_maps_kind_t kind = classify_fd(fd);
    if (kind == BOX_HIDE_MAPS_KIND_NONE) {
        if (atomic_load_explicit(&g_cache_negative, memory_order_acquire)) {
            box_hide_maps_stream_t *expected = NULL;
            atomic_compare_exchange_strong_explicit(&g_streams[fd], &expected, g_ignored,
                                                    memory_order_release,
                                                    memory_order_acquire);
        }
        return NULL;
    }

    box_hide_maps_stream_t *fresh =
            (box_hide_maps_stream_t *)calloc(1, sizeof(*fresh));
    if (fresh == NULL) {
        return NULL;
    }
    fresh->smaps = (kind == BOX_HIDE_MAPS_KIND_SMAPS);
    box_hide_maps_stream_t *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&g_streams[fd], &expected, fresh,
                                                 memory_order_release,
                                                 memory_order_acquire)) {
        free_stream(fresh);
        stream = expected;
    } else {
        stream = fresh;
    }
    return stream == g_ignored ? NULL : stream;
}

static ssize_t passthrough_read(int fd, void *buf, size_t count) {
    box_hide_read_fn_t real = real_read();
    const ssize_t n = real != NULL ? real(fd, buf, count)
                                   : (ssize_t)syscall(__NR_read, fd, buf, count);
    if (n > 0) {
        const box_hide_read_sink_t sink =
                atomic_load_explicit(&g_read_sink, memory_order_acquire);
        if (sink != NULL) {
            sink(fd, buf, (size_t)n);
        }
    }
    return n;
}

static bool stream_slot_present(int fd) {
    if (fd < 0 || !atomic_load_explicit(&g_installed, memory_order_acquire) ||
        g_streams == NULL || fd >= g_fd_capacity) {
        return false;
    }
    return atomic_load_explicit(&g_streams[fd], memory_order_acquire) != NULL;
}

static ssize_t hooked_read(int fd, void *buf, size_t count) {
    box_hide_read_fn_t real = real_read();
    if (real == NULL) {
        return (ssize_t)syscall(__NR_read, fd, buf, count);
    }

    if (buf == NULL || count == 0) {
        return passthrough_read(fd, buf, count);
    }

    if (atomic_load_explicit(&g_line_filter, memory_order_acquire) == NULL &&
        atomic_load_explicit(&g_read_sink, memory_order_acquire) == NULL &&
        !stream_slot_present(fd)) {
        return passthrough_read(fd, buf, count);
    }

    box_hide_maps_stream_t *stream = lookup_stream(fd);
    if (stream == NULL) {
        return passthrough_read(fd, buf, count);
    }

    char chunk[BOX_HIDE_READ_CHUNK];
    for (;;) {
        const long kernel_offset = syscall(__NR_lseek, fd, 0, SEEK_CUR);
        const box_hide_maps_kind_t current_kind =
                kernel_offset <= 0 ? classify_fd(fd)
                                   : (stream->smaps ? BOX_HIDE_MAPS_KIND_SMAPS
                                                    : BOX_HIDE_MAPS_KIND_MAPS);

        bool recycled = false;
        bool produced = false;
        size_t produced_length = 0;
        pthread_mutex_lock(&g_mutex);
        if (atomic_load_explicit(&g_streams[fd], memory_order_relaxed) != stream) {
            recycled = true;
        } else {
            const box_hide_maps_kind_t stream_kind =
                    stream->smaps ? BOX_HIDE_MAPS_KIND_SMAPS : BOX_HIDE_MAPS_KIND_MAPS;
            if (current_kind != stream_kind) {
                atomic_store_explicit(&g_streams[fd], NULL, memory_order_release);
                recycled = true;
            } else if (kernel_offset >= 0) {
                const size_t position = (size_t)kernel_offset;
                if (!stream->position_valid || stream->kernel_position != position) {
                    box_buf_reset(&stream->raw);
                    box_buf_reset(&stream->out);
                    stream->eof = false;
                    stream->suppress_details = false;
                    stream->kernel_position = position;
                    stream->position_valid = true;
                }
            }

            if (!recycled) {
                if (stream->out.size != 0) {
                    produced_length = count < stream->out.size ? count : stream->out.size;
                    memcpy(buf, stream->out.data, produced_length);
                    buf_erase_front(&stream->out, produced_length);
                    produced = true;
                } else if (stream->eof) {
                    pthread_mutex_unlock(&g_mutex);
                    return 0;
                }
            }
        }
        pthread_mutex_unlock(&g_mutex);
        if (recycled) {
            return passthrough_read(fd, buf, count);
        }
        if (produced) {
            return (ssize_t)produced_length;
        }

        const ssize_t read_bytes = real(fd, chunk, sizeof(chunk));
        if (read_bytes < 0) {
            return read_bytes;
        }

        pthread_mutex_lock(&g_mutex);
        if (atomic_load_explicit(&g_streams[fd], memory_order_relaxed) != stream) {
            if (read_bytes > 0) {
                const size_t length = (size_t)read_bytes < count ? (size_t)read_bytes : count;
                memcpy(buf, chunk, length);
                pthread_mutex_unlock(&g_mutex);
                return (ssize_t)length;
            }
            pthread_mutex_unlock(&g_mutex);
            return read_bytes;
        }
        if (read_bytes == 0) {
            process_lines(stream, true);
            stream->eof = true;
            pthread_mutex_unlock(&g_mutex);
            continue;
        }

        stream->kernel_position += (size_t)read_bytes;
        if (!buf_append(&stream->raw, chunk, (size_t)read_bytes)) {
            mark_broken(stream);
            (void)buf_append(&stream->out, stream->raw.data, stream->raw.size);
            (void)buf_append(&stream->out, chunk, (size_t)read_bytes);
            box_buf_reset(&stream->raw);
        } else {
            process_lines(stream, false);
        }
        pthread_mutex_unlock(&g_mutex);
    }
}

static int hooked_close(int fd) {
    box_hide_close_fn_t real = real_close();
    const box_hide_fd_close_sink_t sink =
            atomic_load_explicit(&g_fd_close_sink, memory_order_acquire);
    if (sink != NULL) {
        sink(fd);
    }
    sys_fd_forget_owner(fd);
    if (real == NULL) {
        return sys_close(fd);
    }
    release_stream(fd);
    return real(fd);
}

static off_t hooked_lseek(int fd, off_t offset, int whence) {
    box_hide_lseek_fn_t real = real_lseek();
    if (real == NULL) {
        const off_t result = (off_t)syscall(__NR_lseek, fd, offset, whence);
        if (result != (off_t)-1) {
            reset_stream(fd);
        }
        return result;
    }
    const off_t result = real(fd, offset, whence);
    if (result != (off_t)-1) {
        reset_stream(fd);
    }
    return result;
}

typedef box_buf_t box_hide_token_list_t;

static bool line_range_token(const uint8_t *line, size_t size, char *out, size_t capacity) {
    size_t dash = 0;
    while (dash < size && line[dash] != '-') {
        ++dash;
    }
    if (dash >= size || dash == 0) {
        return false;
    }
    size_t end = dash + 1;
    while (end < size) {
        const char c = (char)line[end];
        if (!is_hex_digit(c) && !(c >= 'A' && c <= 'F')) {
            break;
        }
        ++end;
    }
    if (end == dash + 1 || end + 1 > capacity) {
        return false;
    }
    memcpy(out, line, end);
    out[end] = '\0';
    return true;
}

static bool read_all_from(int fd, bool hooked, box_buf_t *out, bool *oom) {
    char buffer[BOX_HIDE_READ_CHUNK];
    for (;;) {
        const ssize_t n = hooked ? hooked_read(fd, buffer, sizeof(buffer))
                                 : sys_read(fd, buffer, sizeof(buffer));
        if (n < 0) {
            return false;
        }
        if (n == 0) {
            return true;
        }
        if (!buf_append(out, buffer, (size_t)n)) {
            if (oom != NULL) {
                *oom = true;
            }
            return false;
        }
        if (out->size > BOX_HIDE_VERIFY_MAX_BYTES) {
            return false;
        }
    }
}

static bool collect_range_tokens(const uint8_t *text, size_t size,
                                 box_hide_token_list_t *tokens) {
    size_t begin = 0;
    for (;;) {
        const uint8_t *found =
                text == NULL ? NULL : (const uint8_t *)memchr(text + begin, '\n', size - begin);
        const size_t end = found == NULL ? size : (size_t)(found - text);
        if (end > begin) {
            char token[64];
            if (line_range_token(text + begin, end - begin, token, sizeof(token))) {
                if (!buf_append(tokens, token, strlen(token) + 1)) {
                    return false;
                }
            }
        }
        if (found == NULL) {
            break;
        }
        begin = end + 1;
    }
    return true;
}

static size_t token_list_count(const box_hide_token_list_t *tokens) {
    if (tokens->data == NULL) {
        return 0;
    }
    size_t count = 0;
    size_t offset = 0;
    while (offset < tokens->size) {
        ++count;
        offset += strlen((const char *)tokens->data + offset) + 1;
    }
    return count;
}

static bool token_list_contains(const box_hide_token_list_t *tokens, const char *token) {
    if (tokens->data == NULL) {
        return false;
    }
    size_t offset = 0;
    while (offset < tokens->size) {
        const char *item = (const char *)tokens->data + offset;
        if (strcmp(item, token) == 0) {
            return true;
        }
        offset += strlen(item) + 1;
    }
    return false;
}

static bool read_maps_snapshot(bool hooked, box_buf_t *out, bool *oom) {
    const int fd = sys_open("/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    const bool ok = read_all_from(fd, hooked, out, oom);
    if (hooked) {
        release_stream(fd);
    }
    sys_close(fd);
    return ok;
}

static bool verify_map_view_impl(void) {
    if (!atomic_load_explicit(&g_installed, memory_order_acquire) ||
        box_hook_slot_get(&g_read) == NULL) {
        return true;
    }
    box_buf_t raw_before = BOX_BUF_INIT;
    box_buf_t hook_view = BOX_BUF_INIT;
    box_buf_t raw_after = BOX_BUF_INIT;
    box_hide_token_list_t raw_tokens = BOX_BUF_INIT;
    box_hide_token_list_t hook_tokens = BOX_BUF_INIT;
    bool result = true;
    bool oom = false;
    char sample[64];

    if (!read_maps_snapshot(false, &raw_before, &oom)) {
        if (oom) {
            LOGW("map hider: self-check aborted (allocation failure); skipped");
            goto done;
        }
        LOGW("map hider: self-check could not read /proc/self/maps; skipped");
        goto done;
    }
    if (!read_maps_snapshot(true, &hook_view, &oom)) {
        if (oom) {
            LOGW("map hider: self-check aborted (allocation failure); skipped");
            goto done;
        }
        LOGE("map hider: self-check could not read maps through the hook");
        result = false;
        goto done;
    }
    if (!read_maps_snapshot(false, &raw_after, &oom)) {
        if (oom) {
            LOGW("map hider: self-check aborted (allocation failure); skipped");
            goto done;
        }
        LOGW("map hider: self-check could not re-read /proc/self/maps; skipped");
        goto done;
    }

    if (hook_view.size == 0) {
        LOGE("map hider: self-check got an empty maps view through the hook");
        result = false;
        goto done;
    }
    if (raw_before.size == 0 && raw_after.size == 0) {
        LOGE("map hider: self-check got empty raw maps");
        result = false;
        goto done;
    }

    if (!collect_range_tokens(raw_before.data, raw_before.size, &raw_tokens) ||
        !collect_range_tokens(raw_after.data, raw_after.size, &raw_tokens) ||
        !collect_range_tokens(hook_view.data, hook_view.size, &hook_tokens)) {
        LOGW("map hider: self-check aborted (allocation failure); skipped");
        goto done;
    }

    size_t checked = 0;
    size_t fabricated = 0;
    sample[0] = '\0';
    size_t offset = 0;
    while (hook_tokens.data != NULL && offset < hook_tokens.size) {
        const char *token = (const char *)hook_tokens.data + offset;
        ++checked;
        if (!token_list_contains(&raw_tokens, token)) {
            ++fabricated;
            if (sample[0] == '\0') {
                snprintf(sample, sizeof(sample), "%s", token);
            }
        }
        offset += strlen(token) + 1;
    }

    if (fabricated != 0) {
        LOGE("map hider: self-check found %zu fabricated range(s) out of %zu "
             "(first=%s); memory view is inconsistent",
             fabricated, checked, sample);
        result = false;
        goto done;
    }
    LOGI("map hider: self-check ok (%zu ranges, %zu raw)", checked,
         token_list_count(&raw_tokens));

done:
    box_buf_free(&raw_before);
    box_buf_free(&hook_view);
    box_buf_free(&raw_after);
    box_buf_free(&raw_tokens);
    box_buf_free(&hook_tokens);
    return result;
}

int box_hide_install_map_hider(void) {
    pthread_mutex_lock(&g_install_mutex);
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        pthread_mutex_unlock(&g_install_mutex);
        LOGI("map hider already installed");
        return 0;
    }

    _Atomic(box_hide_maps_stream_t *) *table = NULL;
    if (g_streams == NULL) {
        table = (_Atomic(box_hide_maps_stream_t *) *)calloc((size_t)BOX_HIDE_MAX_TRACKED_FD,
                                                            sizeof(*table));
        if (table == NULL) {
            pthread_mutex_unlock(&g_install_mutex);
            LOGE("map hider: unable to allocate fd table");
            return 0;
        }
        for (int i = 0; i < BOX_HIDE_MAX_TRACKED_FD; ++i) {
            atomic_init(&table[i], NULL);
        }
    }

    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (!box_hook_installer_valid(&installer)) {
        free(table);
        pthread_mutex_unlock(&g_install_mutex);
        return 0;
    }

    if (!box_hook_installer_hook(&installer, "read",
                                 (dobby_dummy_func_t)(void (*)(void))&hooked_read, &g_read,
                                 false)) {
        LOGE("map hider: unable to hook read; maps stays unfiltered");
        free(table);
        pthread_mutex_unlock(&g_install_mutex);
        return 0;
    }

    if (table != NULL) {
        g_streams = table;
        g_fd_capacity = BOX_HIDE_MAX_TRACKED_FD;
    }

    if (box_hook_installer_hook(&installer, "close",
                                (dobby_dummy_func_t)(void (*)(void))&hooked_close, &g_close,
                                false)) {
        atomic_store_explicit(&g_cache_negative, true, memory_order_release);
    } else {
        LOGW("map hider: close hook unavailable; every read will be classified");
    }

    if (!box_hook_installer_hook(&installer, "lseek",
                                 (dobby_dummy_func_t)(void (*)(void))&hooked_lseek, &g_lseek,
                                 false)) {
        LOGW("map hider: lseek hook unavailable; re-read after lseek may be stale");
    }

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("map hider installed: %zu hooks", box_hook_installer_installed_count(&installer));

    if (!verify_map_view_impl()) {
        LOGE("map hider: self-check failed; memory view is inconsistent");
    }
    pthread_mutex_unlock(&g_install_mutex);
    return (int)box_hook_installer_installed_count(&installer);
}

bool box_hide_verify_map_view(void) {
    return verify_map_view_impl();
}

void box_hide_set_maps_line_filter(box_hide_maps_line_filter_t filter) {
    atomic_store_explicit(&g_line_filter, filter, memory_order_release);
}

void box_hide_set_read_sink(box_hide_read_sink_t sink) {
    atomic_store_explicit(&g_read_sink, sink, memory_order_release);
}

void box_hide_set_fd_close_sink(box_hide_fd_close_sink_t sink) {
    atomic_store_explicit(&g_fd_close_sink, sink, memory_order_release);
}

bool box_hide_has_map_read_hook(void) {
    return box_hook_slot_get(&g_read) != NULL;
}

bool box_hide_has_fd_close_hook(void) {
    return box_hook_slot_get(&g_close) != NULL;
}
