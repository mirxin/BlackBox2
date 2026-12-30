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

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "hook/hook.h"
#include "log.h"
#include "syscall/syscall.h"

#ifndef __NR_memfd_create
#define __NR_memfd_create 279
#endif
#ifndef __NR_copy_file_range
#define __NR_copy_file_range 285
#endif
#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef __NR_getrandom
#define __NR_getrandom 278
#endif

#define BOX_CRC_MAX_SLOTS BOX_CRC_MAX_IMAGE_MODULES
#define BOX_CRC_MAX_APP_DIRS 6
#define BOX_CRC_MIN_REFRESH_INTERVAL_NS (250 * 1000 * 1000)
#define BOX_CRC_TMP_DIR_CANDIDATE_COUNT 8

static int64_t monotonic_ns(void) {
    struct timespec ts;
    memset(&ts, 0, sizeof(ts));
    if (syscall(__NR_clock_gettime, CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static off_t image_container_size(const box_crc_image_module_t *module) {
    return (off_t)module->file_size;
}

static void image_file_name(char *buffer, size_t size, int pid, uint32_t token, size_t index,
                            const char *suffix) {
    snprintf(buffer, size, ".art_cache_%d_%08x_%zu.%s", pid, token, index, suffix);
}

typedef struct box_crc_snapshot_slot {
    _Atomic bool ready;
    _Atomic bool filled;
    _Atomic int64_t last_refresh_ns;
    _Atomic uint64_t last_hook_generation;
    bool memfd;
    bool warned;
    int stable_fd;
    int owner_pid;
    uint32_t token;
    char path[PATH_MAX];
    char temp_path[PATH_MAX];
} box_crc_snapshot_slot_t;

static box_crc_snapshot_slot_t g_slots[BOX_CRC_MAX_SLOTS];
static pthread_mutex_t g_slot_mutex = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint32_t g_image_token;
static char g_container_directory[32];

static uint32_t create_image_token(void) {
    uint32_t token = 0;
    if (syscall(__NR_getrandom, &token, sizeof(token), 0) != (long)sizeof(token) ||
        token == 0) {
        token = (uint32_t)syscall(__NR_getpid) ^ (uint32_t)monotonic_ns() ^
                (uint32_t)(uintptr_t)&g_image_token;
    }
    return token != 0 ? token : 1u;
}

static uint32_t ensure_image_token_locked(void) {
    uint32_t token = atomic_load_explicit(&g_image_token, memory_order_relaxed);
    if (token == 0) {
        token = create_image_token();
        snprintf(g_container_directory, sizeof(g_container_directory), ".art_%08x", token);
        atomic_store_explicit(&g_image_token, token, memory_order_release);
    }
    return token;
}

const char *box_crc_container_directory(void) {
    if (atomic_load_explicit(&g_image_token, memory_order_acquire) == 0) {
        return "";
    }
    return g_container_directory;
}

static bool refresh_not_due(const box_crc_snapshot_slot_t *slot) {
    int64_t last = atomic_load_explicit(&slot->last_refresh_ns, memory_order_acquire);
    if (last == 0 || monotonic_ns() - last >= BOX_CRC_MIN_REFRESH_INTERVAL_NS) {
        return false;
    }
    return atomic_load_explicit(&slot->last_hook_generation, memory_order_acquire) ==
           box_hook_install_generation();
}

static char g_tmp_dir[PATH_MAX];
static size_t g_ready_count = 0;

typedef struct box_crc_write_plan {
    uint64_t offset;
    uintptr_t source;
    size_t length;
} box_crc_write_plan_t;

static bool write_all_at(int fd, const void *data, size_t length, uint64_t offset) {
    const uint8_t *bytes = (const uint8_t *)data;
    while (length != 0) {
        long written = syscall(__NR_pwrite64, fd, bytes, length, (off_t)offset);
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (written == 0) {
            return false;
        }
        size_t step = (size_t)written;
        bytes += step;
        length -= step;
        offset += step;
    }
    return true;
}

static bool copy_range_all(int dst_fd, int src_fd, uint64_t length) {
    uint64_t done = 0;
    while (done < length) {
        long copied = syscall(__NR_copy_file_range, src_fd, NULL, dst_fd, NULL,
                              (size_t)(length - done), 0u);
        if (copied > 0) {
            done += (uint64_t)copied;
            continue;
        }
        if (copied == 0) {
            return false;
        }
        if (errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

static bool write_live_memory_at(int fd, uintptr_t source, size_t length, uint64_t offset) {
    uint8_t chunk[32768];
    size_t done = 0;
    while (done < length) {
        size_t step = length - done;
        if (step > sizeof(chunk)) {
            step = sizeof(chunk);
        }
        if (box_syscall_read_self_memory(source + done, chunk, step) != step) {
            return false;
        }
        if (!write_all_at(fd, chunk, step, offset + done)) {
            return false;
        }
        done += step;
    }
    return true;
}

static bool fill_image_locked(size_t module_index, int fd) {
    box_crc_image_module_t module;
    memset(&module, 0, sizeof(module));
    if (fd < 0 || !box_crc_copy_image_module(module_index, &module)) {
        return false;
    }
    if (syscall(__NR_ftruncate, fd, image_container_size(&module)) != 0) {
        return false;
    }

    box_crc_image_reader_t reader;
    box_crc_image_reader_init(&reader);
    if (!box_crc_image_reader_open(&reader, module_index)) {
        box_crc_image_reader_release(&reader);
        return false;
    }

    bool copied_in_kernel = false;
    if (module.file_size != 0) {
        copied_in_kernel = copy_range_all(fd, box_crc_image_reader_native_fd(&reader),
                                          module.file_size);
    }

    if (!copied_in_kernel) {
        uint8_t chunk[16384];
        size_t copied = 0;
        while (copied < module.file_size) {
            size_t step = module.file_size - copied;
            if (step > sizeof(chunk)) {
                step = sizeof(chunk);
            }
            if (!box_crc_image_reader_read(&reader, (uint64_t)copied, chunk, step)) {
                box_crc_image_reader_release(&reader);
                return false;
            }
            if (!write_all_at(fd, chunk, step, (uint64_t)copied)) {
                box_crc_image_reader_release(&reader);
                return false;
            }
            copied += step;
        }
    }

    size_t generation = box_crc_image_generation();

    static box_crc_write_plan_t s_plans[BOX_CRC_MAX_IMAGE_RANGES];
    static size_t s_plan_begin[BOX_CRC_MAX_IMAGE_MODULES];
    static size_t s_plan_end[BOX_CRC_MAX_IMAGE_MODULES];
    static bool s_plan_built = false;
    static size_t s_plan_generation = SIZE_MAX;

    if (!s_plan_built || s_plan_generation != generation) {
        static box_crc_image_range_t s_range_copy[BOX_CRC_MAX_IMAGE_RANGES];
        size_t range_count = box_crc_copy_image_ranges(s_range_copy, BOX_CRC_MAX_IMAGE_RANGES);
        size_t cursor = 0;
        size_t module_total = box_crc_image_module_count();
        for (size_t index = 0; index < module_total && index < BOX_CRC_MAX_IMAGE_MODULES;
             ++index) {
            s_plan_begin[index] = cursor;
            for (size_t i = 0; i < range_count && cursor < BOX_CRC_MAX_IMAGE_RANGES; ++i) {
                const box_crc_image_range_t *range = &s_range_copy[i];
                if (range->module != index) {
                    continue;
                }
                size_t length = (size_t)(range->end - range->begin);
                if (length > range->file_size) {
                    length = range->file_size;
                }
                if (length == 0) {
                    continue;
                }
                s_plans[cursor].offset = (uint64_t)range->file_offset;
                s_plans[cursor].source = range->begin;
                s_plans[cursor].length = length;
                ++cursor;
            }
            s_plan_end[index] = cursor;
        }
        for (size_t index = module_total; index < BOX_CRC_MAX_IMAGE_MODULES; ++index) {
            s_plan_begin[index] = cursor;
            s_plan_end[index] = cursor;
        }
        s_plan_built = true;
        s_plan_generation = generation;
    }

    size_t plan_begin = module_index < BOX_CRC_MAX_IMAGE_MODULES ? s_plan_begin[module_index] : 0;
    size_t plan_end = module_index < BOX_CRC_MAX_IMAGE_MODULES ? s_plan_end[module_index] : 0;
    for (size_t i = plan_begin; i < plan_end; ++i) {
        const box_crc_write_plan_t *plan = &s_plans[i];
        if (!write_live_memory_at(fd, plan->source, plan->length, plan->offset)) {
            box_crc_image_reader_release(&reader);
            return false;
        }
    }

    static _Atomic int verify_logs;
    if (atomic_fetch_add_explicit(&verify_logs, 1, memory_order_relaxed) < 3) {
        static box_crc_image_range_t s_verify_ranges[BOX_CRC_MAX_IMAGE_RANGES];
        size_t verify_count =
                box_crc_copy_image_ranges(s_verify_ranges, BOX_CRC_MAX_IMAGE_RANGES);
        size_t verified = 0;
        size_t mismatched = 0;
        for (size_t i = 0; i < verify_count; ++i) {
            const box_crc_image_range_t *range = &s_verify_ranges[i];
            if (range->module != module_index || range->file_size < 16) {
                continue;
            }
            uint8_t in_file[16];
            uint8_t live[16];
            memset(in_file, 0, sizeof(in_file));
            memset(live, 0, sizeof(live));
            if (syscall(__NR_pread64, fd, in_file, sizeof(in_file), (off_t)range->file_offset) !=
                (long)sizeof(in_file)) {
                continue;
            }
            if (box_syscall_read_self_memory(range->begin, live, sizeof(live)) !=
                sizeof(live)) {
                continue;
            }
            ++verified;
            if (memcmp(in_file, live, sizeof(in_file)) != 0) {
                ++mismatched;
                LOGW("crc: image mismatch for %s at file offset %lx", module.name,
                     (unsigned long)range->file_offset);
            }
        }
        LOGI("crc: image verify for %s: %zu sampled, %zu mismatched", module.name, verified,
             mismatched);
    }
    box_crc_image_reader_release(&reader);
    return true;
}

static int create_memfd(const char *name) {
    return (int)syscall(__NR_memfd_create, name, (unsigned int)MFD_CLOEXEC);
}

static bool path_is_openable(const char *path) {
    int fd = (int)syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    sys_close(fd);
    return true;
}

static bool create_memfd_slot_locked(size_t index) {
    box_crc_snapshot_slot_t *slot = &g_slots[index];
    box_crc_image_module_t module;
    memset(&module, 0, sizeof(module));
    if (!box_crc_copy_image_module(index, &module)) {
        return false;
    }
    const uint32_t token = ensure_image_token_locked();
    int pid = (int)syscall(__NR_getpid);
    char name[64];
    image_file_name(name, sizeof(name), pid, token, index, "bin");
    int fd = create_memfd(name);
    if (fd < 0) {
        return false;
    }
    if (syscall(__NR_ftruncate, fd, image_container_size(&module)) != 0) {
        sys_close(fd);
        return false;
    }
    slot->memfd = true;
    slot->stable_fd = fd;
    slot->owner_pid = pid;
    slot->token = token;
    snprintf(slot->path, sizeof(slot->path), "/proc/self/fd/%d", fd);
    if (!path_is_openable(slot->path)) {
        sys_close(fd);
        slot->stable_fd = -1;
        slot->memfd = false;
        slot->owner_pid = 0;
        slot->token = 0;
        slot->path[0] = '\0';
        return false;
    }
    return true;
}

static bool refresh_memfd_locked(size_t index) {
    box_crc_snapshot_slot_t *slot = &g_slots[index];
    const uint64_t hook_generation = box_hook_install_generation();
    int pid = slot->owner_pid != 0 ? slot->owner_pid : (int)syscall(__NR_getpid);
    char name[64];
    image_file_name(name, sizeof(name), pid, slot->token, index, "bin");
    int temp = create_memfd(name);
    if (temp < 0) {
        return false;
    }
    if (!fill_image_locked(index, temp)) {
        int error = errno;
        sys_close(temp);
        errno = error;
        return false;
    }
    if (sys_dup2(temp, slot->stable_fd) != slot->stable_fd) {
        int error = errno;
        sys_close(temp);
        errno = error;
        return false;
    }
    sys_close(temp);
    syscall(SYS_fcntl, slot->stable_fd, F_SETFD, FD_CLOEXEC);
    atomic_store_explicit(&slot->last_hook_generation, hook_generation, memory_order_release);
    return true;
}

static bool refresh_file_locked(size_t index) {
    box_crc_snapshot_slot_t *slot = &g_slots[index];
    const uint64_t hook_generation = box_hook_install_generation();
    int fd = (int)syscall(__NR_openat, AT_FDCWD, slot->temp_path,
                          O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        return false;
    }
    bool filled = fill_image_locked(index, fd);
    int error = errno;
    sys_close(fd);
    if (!filled) {
        syscall(__NR_unlinkat, AT_FDCWD, slot->temp_path, 0);
        errno = error;
        return false;
    }
    if (syscall(__NR_renameat, AT_FDCWD, slot->temp_path, AT_FDCWD, slot->path) != 0) {
        int rename_error = errno;
        syscall(__NR_unlinkat, AT_FDCWD, slot->temp_path, 0);
        errno = rename_error;
        return false;
    }
    atomic_store_explicit(&slot->last_hook_generation, hook_generation, memory_order_release);
    return true;
}

static const char *g_tmp_dir_candidates[BOX_CRC_TMP_DIR_CANDIDATE_COUNT];
static _Atomic bool g_tmp_dir_candidates_ready;

static const char *const *tmp_dir_candidates(void) {
    if (!atomic_load_explicit(&g_tmp_dir_candidates_ready, memory_order_acquire)) {
        g_tmp_dir_candidates[0] = getenv("TMPDIR");
        g_tmp_dir_candidates[1] = getenv("TMP");
        g_tmp_dir_candidates[2] = getenv("TEMP");
        g_tmp_dir_candidates[3] = getenv("HOME");
        g_tmp_dir_candidates[4] = getenv("EXTERNAL_STORAGE");
        g_tmp_dir_candidates[5] = "/data/local/tmp";
        g_tmp_dir_candidates[6] = "/sdcard";
        g_tmp_dir_candidates[7] = "/storage/emulated/0";
        atomic_store_explicit(&g_tmp_dir_candidates_ready, true, memory_order_release);
    }
    return g_tmp_dir_candidates;
}

static bool is_directory(const char *dir) {
    struct stat st;
    memset(&st, 0, sizeof(st));
    return syscall(__NR_newfstatat, AT_FDCWD, dir, &st, 0) == 0 && S_ISDIR(st.st_mode);
}

static bool try_file_slot_locked(size_t index, const char *dir) {
    box_crc_snapshot_slot_t *slot = &g_slots[index];
    box_crc_image_module_t module;
    memset(&module, 0, sizeof(module));
    if (!box_crc_copy_image_module(index, &module)) {
        return false;
    }
    const uint32_t token = ensure_image_token_locked();
    char subdir[PATH_MAX];
    int subdir_length = snprintf(subdir, sizeof(subdir), "%s/%s", dir, g_container_directory);
    if (subdir_length <= 0 || (size_t)subdir_length >= sizeof(subdir)) {
        return false;
    }
    if (syscall(__NR_mkdirat, AT_FDCWD, subdir, 0700) != 0 && errno != EEXIST) {
        slot->path[0] = '\0';
        slot->temp_path[0] = '\0';
        return false;
    }

    int pid = (int)syscall(__NR_getpid);
    char name[64];
    image_file_name(name, sizeof(name), pid, token, index, "bin");
    int path_length = snprintf(slot->path, sizeof(slot->path), "%s/%s", subdir, name);
    image_file_name(name, sizeof(name), pid, token, index, "tmp");
    int temp_length = snprintf(slot->temp_path, sizeof(slot->temp_path), "%s/%s", subdir, name);
    if (path_length <= 0 || (size_t)path_length >= sizeof(slot->path) || temp_length <= 0 ||
        (size_t)temp_length >= sizeof(slot->temp_path)) {
        slot->path[0] = '\0';
        slot->temp_path[0] = '\0';
        return false;
    }

    int fd = (int)syscall(__NR_openat, AT_FDCWD, slot->path,
                          O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        slot->path[0] = '\0';
        slot->temp_path[0] = '\0';
        return false;
    }
    bool sized = syscall(__NR_ftruncate, fd, image_container_size(&module)) == 0;
    sys_close(fd);
    if (!sized) {
        syscall(__NR_unlinkat, AT_FDCWD, slot->path, 0);
        slot->path[0] = '\0';
        slot->temp_path[0] = '\0';
        return false;
    }
    slot->owner_pid = pid;
    slot->token = token;
    slot->memfd = false;
    return true;
}

typedef struct box_crc_app_dir_context {
    char (*dirs)[PATH_MAX];
    size_t max;
    size_t used;
} box_crc_app_dir_context_t;

static bool visit_app_dir(const box_syscall_maps_entry_t *entry, void *context) {
    box_crc_app_dir_context_t *app = (box_crc_app_dir_context_t *)context;
    if (app->used >= app->max) {
        return false;
    }
    const char *prefix = NULL;
    if (strncmp(entry->path, "/data/data/", 11) == 0) {
        prefix = "/data/data/";
    } else if (strncmp(entry->path, "/data/user/0/", 13) == 0) {
        prefix = "/data/user/0/";
    } else {
        return true;
    }
    const char *rest = entry->path + strlen(prefix);
    const char *slash = strchr(rest, '/');
    if (slash == NULL || slash == rest) {
        return true;
    }
    size_t package_length = (size_t)(slash - rest);
    if (package_length + 1 >= PATH_MAX) {
        return true;
    }
    char package[PATH_MAX];
    memcpy(package, rest, package_length);
    package[package_length] = '\0';

    static const char *const suffixes[] = {"/cache", "/files", "/code_cache"};
    static const size_t suffix_count = sizeof(suffixes) / sizeof(suffixes[0]);
    for (size_t s = 0; s < suffix_count; ++s) {
        if (app->used >= app->max) {
            break;
        }
        const char *suffix = suffixes[s];
        char candidate[PATH_MAX];
        int length = snprintf(candidate, sizeof(candidate), "%s%s%s", prefix, package, suffix);
        if (length <= 0 || (size_t)length >= sizeof(candidate)) {
            continue;
        }
        bool duplicate = false;
        for (size_t i = 0; i < app->used; ++i) {
            if (strcmp(app->dirs[i], candidate) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            snprintf(app->dirs[app->used], PATH_MAX, "%s", candidate);
            ++app->used;
        }
    }
    return app->used < app->max;
}

static void collect_app_dirs(char dirs[][PATH_MAX], size_t max, size_t *count) {
    box_crc_app_dir_context_t app;
    app.dirs = dirs;
    app.max = max;
    app.used = *count;
    box_syscall_for_each_maps_entry(visit_app_dir, &app);
    *count = app.used;
}

static bool init_file_slot_locked(size_t index) {
    if (g_tmp_dir[0] != '\0' && try_file_slot_locked(index, g_tmp_dir)) {
        return true;
    }
    g_tmp_dir[0] = '\0';
    const char *const *candidates = tmp_dir_candidates();
    for (size_t c = 0; c < BOX_CRC_TMP_DIR_CANDIDATE_COUNT; ++c) {
        const char *dir = candidates[c];
        if (dir == NULL || dir[0] != '/' || !is_directory(dir)) {
            continue;
        }
        if (try_file_slot_locked(index, dir)) {
            snprintf(g_tmp_dir, sizeof(g_tmp_dir), "%s", dir);
            return true;
        }
    }

    char app_dirs[BOX_CRC_MAX_APP_DIRS][PATH_MAX];
    memset(app_dirs, 0, sizeof(app_dirs));
    size_t app_dir_count = 0;
    collect_app_dirs(app_dirs, BOX_CRC_MAX_APP_DIRS, &app_dir_count);
    for (size_t i = 0; i < app_dir_count; ++i) {
        if (!is_directory(app_dirs[i])) {
            continue;
        }
        if (try_file_slot_locked(index, app_dirs[i])) {
            snprintf(g_tmp_dir, sizeof(g_tmp_dir), "%s", app_dirs[i]);
            return true;
        }
    }
    return false;
}

static bool init_slot_locked(size_t index) {
    box_crc_snapshot_slot_t *slot = &g_slots[index];
    if (atomic_load_explicit(&slot->ready, memory_order_acquire)) {
        return true;
    }

    if (init_file_slot_locked(index)) {
        if (path_is_openable(slot->path)) {
            atomic_store_explicit(&slot->ready, true, memory_order_release);
            ++g_ready_count;
            LOGI("crc: image container for module %zu ready at %s", index, slot->path);
            return true;
        }
        LOGW("crc: temp file %s not openable, falling back to memfd", slot->path);
        syscall(__NR_unlinkat, AT_FDCWD, slot->path, 0);
        slot->path[0] = '\0';
        slot->temp_path[0] = '\0';
        slot->owner_pid = 0;
        slot->token = 0;
        g_tmp_dir[0] = '\0';
    }

    if (create_memfd_slot_locked(index)) {
        atomic_store_explicit(&slot->ready, true, memory_order_release);
        ++g_ready_count;
        LOGI("crc: image container for module %zu ready at %s", index, slot->path);
        return true;
    }

    LOGW("crc: no usable image container for module %zu", index);
    return false;
}

const char *box_crc_refresh_image_file(size_t module_index) {
    if (module_index >= box_crc_image_module_count()) {
        return NULL;
    }
    box_crc_snapshot_slot_t *slot = &g_slots[module_index];

    if (atomic_load_explicit(&slot->ready, memory_order_acquire) &&
        atomic_load_explicit(&slot->filled, memory_order_acquire) && refresh_not_due(slot)) {
        return slot->path;
    }

    pthread_mutex_lock(&g_slot_mutex);
    if (!atomic_load_explicit(&slot->ready, memory_order_acquire) &&
        !init_slot_locked(module_index)) {
        pthread_mutex_unlock(&g_slot_mutex);
        return NULL;
    }
    if (atomic_load_explicit(&slot->filled, memory_order_acquire) && refresh_not_due(slot)) {
        const char *path = slot->path;
        pthread_mutex_unlock(&g_slot_mutex);
        return path;
    }
    bool refreshed = slot->memfd ? refresh_memfd_locked(module_index)
                                 : refresh_file_locked(module_index);
    if (!refreshed) {
        int error = errno;
        if (!slot->warned) {
            slot->warned = true;
            LOGW("crc: refresh image for module %zu failed: %s", module_index,
                 strerror(error));
        }
        if (!atomic_load_explicit(&slot->filled, memory_order_acquire)) {
            pthread_mutex_unlock(&g_slot_mutex);
            return NULL;
        }
        const char *path = slot->path;
        pthread_mutex_unlock(&g_slot_mutex);
        return path;
    }
    atomic_store_explicit(&slot->filled, true, memory_order_release);
    atomic_store_explicit(&slot->last_refresh_ns, monotonic_ns(), memory_order_release);
    const char *path = slot->path;
    pthread_mutex_unlock(&g_slot_mutex);
    return path;
}

size_t box_crc_module_index_for_image_path(const char *path) {
    if (path == NULL) {
        return SIZE_MAX;
    }
    const char *marker = path;
    const char *pid_digits = NULL;
    for (;;) {
        marker = strstr(marker, ".art_cache_");
        if (marker == NULL) {
            return SIZE_MAX;
        }
        const char *digits = marker + sizeof(".art_cache_") - 1;
        const char *cursor = digits;
        while (*cursor >= '0' && *cursor <= '9') {
            ++cursor;
        }
        bool candidate = false;
        if (cursor != digits && *cursor == '_') {
            const char token_first = cursor[1];
            candidate = (token_first >= '0' && token_first <= '9') ||
                        (token_first >= 'a' && token_first <= 'f');
        }
        if (candidate) {
            pid_digits = digits;
            break;
        }
        marker = digits;
    }

    const char *p = pid_digits;
    size_t pid_value = 0;
    while (*p >= '0' && *p <= '9') {
        size_t digit = (size_t)(*p - '0');
        if (pid_value > (SIZE_MAX - digit) / 10) {
            return SIZE_MAX;
        }
        pid_value = pid_value * 10 + digit;
        ++p;
    }
    if (*p != '_') {
        return SIZE_MAX;
    }
    ++p;
    uint32_t token_value = 0;
    const char *token_digits = p;
    while (1) {
        const char c = *p;
        uint32_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = (uint32_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = (uint32_t)(c - 'a' + 10);
        } else {
            break;
        }
        token_value = (token_value << 4) | digit;
        ++p;
    }
    if (p == token_digits || *p != '_') {
        return SIZE_MAX;
    }
    ++p;
    size_t index = 0;
    const char *index_digits = p;
    while (*p >= '0' && *p <= '9') {
        size_t digit = (size_t)(*p - '0');
        if (index > (SIZE_MAX - digit) / 10) {
            return SIZE_MAX;
        }
        index = index * 10 + digit;
        ++p;
    }
    if (p == index_digits) {
        return SIZE_MAX;
    }
    if (strcmp(p, ".bin") != 0 && strcmp(p, ".bin (deleted)") != 0) {
        return SIZE_MAX;
    }
    if (index >= BOX_CRC_MAX_SLOTS) {
        return SIZE_MAX;
    }
    const box_crc_snapshot_slot_t *slot = &g_slots[index];
    if (!atomic_load_explicit(&slot->ready, memory_order_acquire) || slot->path[0] == '\0') {
        return SIZE_MAX;
    }
    if (pid_value != (size_t)slot->owner_pid) {
        return SIZE_MAX;
    }
    if (token_value != slot->token) {
        return SIZE_MAX;
    }
    if (slot->memfd) {
        if (strncmp(path, "/memfd:", 7) != 0) {
            return SIZE_MAX;
        }
    } else if (g_container_directory[0] == '\0' ||
               strstr(path, g_container_directory) == NULL) {
        return SIZE_MAX;
    }
    return index;
}

size_t box_crc_prepare_image_files(void) {
    pthread_mutex_lock(&g_slot_mutex);
    size_t count = box_crc_image_module_count();
    for (size_t i = 0; i < count; ++i) {
        init_slot_locked(i);
    }
    if (g_ready_count != 0) {
        LOGI("crc: %zu/%zu module image container(s) created", g_ready_count, count);
    }
    size_t ready = g_ready_count;
    pthread_mutex_unlock(&g_slot_mutex);
    return ready;
}

size_t box_crc_ready_image_file_count(void) {
    pthread_mutex_lock(&g_slot_mutex);
    size_t ready = g_ready_count;
    pthread_mutex_unlock(&g_slot_mutex);
    return ready;
}

bool box_crc_image_container_active(size_t module_index) {
    if (module_index >= BOX_CRC_MAX_SLOTS) {
        return false;
    }
    const box_crc_snapshot_slot_t *slot = &g_slots[module_index];
    return atomic_load_explicit(&slot->ready, memory_order_acquire);
}

bool box_crc_ensure_image_container(size_t module_index) {
    if (module_index >= BOX_CRC_MAX_SLOTS || module_index >= box_crc_image_module_count()) {
        return false;
    }
    if (atomic_load_explicit(&g_slots[module_index].ready, memory_order_acquire)) {
        return true;
    }
    pthread_mutex_lock(&g_slot_mutex);
    bool ok = init_slot_locked(module_index);
    pthread_mutex_unlock(&g_slot_mutex);
    return ok;
}
