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

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <link.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "common/xdl-bridge.h"
#include "log.h"
#include "syscall/syscall.h"

#define BOX_CRC_MAX_IMAGE_BYTES (256ull * 1024 * 1024)

static const char *const g_target_modules[] = {
        "libc.so",
        "libart.so",
        "libm.so",
        "libdl.so",
        "liblog.so",
        "libandroid_runtime.so",
        "libnativehelper.so",
        "libbinder.so",
        "libutils.so",
        "libbase.so",
        "libcutils.so",
};
#define BOX_CRC_TARGET_MODULE_COUNT (sizeof(g_target_modules) / sizeof(g_target_modules[0]))

/* 三缓冲不可变快照：写者只改写读者计数为 0 的非活动缓冲，抢不到就放弃本次发布。 */
typedef struct box_crc_image_table {
    box_crc_image_range_t ranges[BOX_CRC_MAX_IMAGE_RANGES];
    size_t range_count;
    box_crc_image_module_t modules[BOX_CRC_MAX_IMAGE_MODULES];
    size_t module_count;
} box_crc_image_table_t;

#define BOX_CRC_TABLE_COUNT 3

static box_crc_image_table_t g_tables[BOX_CRC_TABLE_COUNT];
static _Atomic size_t g_active_table;
static _Atomic uint32_t g_reader_count[BOX_CRC_TABLE_COUNT];
static pthread_mutex_t g_table_mutex = PTHREAD_MUTEX_INITIALIZER;
static _Atomic size_t g_generation;
static box_crc_image_table_t g_draft;

static const box_crc_image_table_t *active_table(void) {
    return &g_tables[atomic_load_explicit(&g_active_table, memory_order_acquire)];
}

typedef struct box_crc_table_read {
    const box_crc_image_table_t *table;
    size_t index;
} box_crc_table_read_t;

static box_crc_table_read_t table_read_begin(void) {
    box_crc_table_read_t view;
    view.table = NULL;
    view.index = 0;
    for (int retry = 0;; ++retry) {
        size_t index = atomic_load_explicit(&g_active_table, memory_order_acquire);
        size_t generation = atomic_load_explicit(&g_generation, memory_order_acquire);
        atomic_fetch_add_explicit(&g_reader_count[index], 1u, memory_order_acq_rel);
        if (atomic_load_explicit(&g_active_table, memory_order_acquire) == index &&
            atomic_load_explicit(&g_generation, memory_order_acquire) == generation) {
            view.index = index;
            view.table = &g_tables[index];
            return view;
        }
        atomic_fetch_sub_explicit(&g_reader_count[index], 1u, memory_order_acq_rel);
        if ((retry & 15) == 15) {
            sched_yield();
        }
    }
}

static void table_read_end(box_crc_table_read_t *view) {
    atomic_fetch_sub_explicit(&g_reader_count[view->index], 1u, memory_order_acq_rel);
}

static bool wait_for_table_readers(size_t index) {
    for (int round = 0; round < 2000; ++round) {
        if (atomic_load_explicit(&g_reader_count[index], memory_order_acquire) == 0u) {
            return true;
        }
        if ((round & 63) == 0) {
            sched_yield();
        }
    }
    for (int round = 0; round < 20; ++round) {
        if (atomic_load_explicit(&g_reader_count[index], memory_order_acquire) == 0u) {
            return true;
        }
        struct timespec pause;
        pause.tv_sec = 0;
        pause.tv_nsec = 2000000;
        syscall(__NR_nanosleep, &pause, NULL);
    }
    return atomic_load_explicit(&g_reader_count[index], memory_order_acquire) == 0u;
}

static bool publish_table(const box_crc_image_table_t *draft) {
    size_t active = atomic_load_explicit(&g_active_table, memory_order_acquire);
    for (size_t attempt = 0; attempt < 2; ++attempt) {
        for (size_t step = 1; step < BOX_CRC_TABLE_COUNT; ++step) {
            size_t candidate = (active + step) % BOX_CRC_TABLE_COUNT;
            if (atomic_load_explicit(&g_reader_count[candidate], memory_order_acquire) != 0u) {
                continue;
            }
            if (!wait_for_table_readers(candidate)) {
                continue;
            }
            memcpy(&g_tables[candidate], draft, sizeof(g_tables[candidate]));
            atomic_store_explicit(&g_active_table, candidate, memory_order_release);
            atomic_fetch_add_explicit(&g_generation, 1u, memory_order_release);
            return true;
        }
        sched_yield();
    }
    return false;
}

static bool equals_ignore_case(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool module_wanted(const char *path) {
    const char *base = path_basename(path);
    for (size_t i = 0; i < BOX_CRC_TARGET_MODULE_COUNT; ++i) {
        const char *name = g_target_modules[i];
        if (equals_ignore_case(name, base) || strcmp(name, path) == 0) {
            return true;
        }
    }
    return false;
}

static int raw_open_readonly(const char *path) {
    return (int)syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC);
}

static bool raw_fstat(int fd, struct stat *st) {
    return syscall(__NR_fstat, fd, st) == 0;
}

static void raw_close(int fd) {
    sys_close(fd);
}

static bool pread_full(int fd, uint64_t offset, void *buffer, size_t length);

static bool path_equals_module(const char *path, const char *module_path) {
    size_t length = strlen(module_path);
    if (length == 0 || strncmp(path, module_path, length) != 0) {
        return false;
    }
    const char *rest = path + length;
    return *rest == '\0' || strcmp(rest, " (deleted)") == 0;
}

typedef struct box_crc_load_bias_context {
    const char *path;
    uintptr_t found;
} box_crc_load_bias_context_t;

static bool visit_load_bias(const box_syscall_maps_entry_t *entry, void *context) {
    box_crc_load_bias_context_t *load = (box_crc_load_bias_context_t *)context;
    if (entry->path[0] != '/') {
        return true;
    }
    char stripped[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, stripped, sizeof(stripped));
    if (!path_equals_module(stripped, load->path)) {
        return true;
    }
    if (entry->offset != 0) {
        return true;
    }
    load->found = (uintptr_t)entry->start;
    return false;
}

static uintptr_t module_load_bias(const char *path) {
    if (path == NULL || path[0] != '/') {
        return 0;
    }
    box_crc_load_bias_context_t load;
    load.path = path;
    load.found = 0;
    box_syscall_for_each_maps_entry(visit_load_bias, &load);
    return load.found;
}

typedef struct box_crc_scan_state {
    box_crc_image_table_t *draft;
} box_crc_scan_state_t;

static bool range_in_bounds(uintptr_t base, const ElfW(Phdr) *ph) {
    uintptr_t vaddr = (uintptr_t)ph->p_vaddr;
    uintptr_t memsz = (uintptr_t)ph->p_memsz;
    if (vaddr > UINTPTR_MAX - base) {
        return false;
    }
    uintptr_t begin = base + vaddr;
    return memsz <= UINTPTR_MAX - begin;
}

static int collect_module(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_crc_scan_state_t *state = (box_crc_scan_state_t *)data;
    if (state == NULL || info == NULL || info->dlpi_phdr == NULL || info->dlpi_phnum == 0) {
        return 0;
    }

    const char *name = info->dlpi_name;
    if (name == NULL || name[0] != '/') {
        return 0;
    }

    char path[PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s", name);
    if (written <= 0 || (size_t)written >= sizeof(path)) {
        return 0;
    }
    if (!module_wanted(path)) {
        return 0;
    }

    box_crc_image_table_t *draft = state->draft;
    for (size_t i = 0; i < draft->module_count; ++i) {
        if (strcmp(draft->modules[i].path, path) == 0) {
            return 0;
        }
    }

    if (draft->module_count >= BOX_CRC_MAX_IMAGE_MODULES) {
        LOGW("crc: module table full, %s skipped", path);
        return 0;
    }

    int fd = raw_open_readonly(path);
    if (fd < 0) {
        LOGW("crc: open %s failed: %s", path, strerror(errno));
        return 0;
    }
    struct stat st;
    memset(&st, 0, sizeof(st));
    if (!raw_fstat(fd, &st) || st.st_size <= 0) {
        raw_close(fd);
        return 0;
    }
    if ((uint64_t)st.st_size > BOX_CRC_MAX_IMAGE_BYTES) {
        LOGW("crc: %s too large (%" PRIu64 " bytes), skipped", path,
             (uint64_t)st.st_size);
        raw_close(fd);
        return 0;
    }
    size_t image_size = (size_t)st.st_size;

    size_t module_index = draft->module_count;
    size_t added = 0;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_LOAD) {
            continue;
        }
        if (ph->p_memsz == 0 || ph->p_filesz == 0) {
            continue;
        }
        if (!range_in_bounds((uintptr_t)info->dlpi_addr, ph)) {
            continue;
        }
        if ((uint64_t)ph->p_offset > (uint64_t)st.st_size) {
            continue;
        }
        if ((uint64_t)ph->p_filesz > (uint64_t)st.st_size - (uint64_t)ph->p_offset) {
            LOGW("crc: %s PT_LOAD beyond EOF, skipped", path);
            continue;
        }
        if (draft->range_count >= BOX_CRC_MAX_IMAGE_RANGES) {
            LOGW("crc: range table full, %s partially indexed", path);
            break;
        }
        box_crc_image_range_t *range = &draft->ranges[draft->range_count];
        range->begin = (uintptr_t)info->dlpi_addr + (uintptr_t)ph->p_vaddr;
        range->end = range->begin + (uintptr_t)ph->p_memsz;
        range->file_offset = (uintptr_t)ph->p_offset;
        range->file_size = (size_t)ph->p_filesz;
        range->module = module_index;
        range->writable = (ph->p_flags & PF_W) != 0;
        ++draft->range_count;
        ++added;
    }

    if (added == 0) {
        raw_close(fd);
        return 0;
    }

    box_crc_image_module_t *module = &draft->modules[module_index];
    snprintf(module->name, sizeof(module->name), "%s", path_basename(path));
    snprintf(module->path, sizeof(module->path), "%s", path);
    module->base = (uintptr_t)info->dlpi_addr;
    module->file_size = image_size;
    module->dev = (uint64_t)st.st_dev;
    module->ino = (uint64_t)st.st_ino;
    raw_close(fd);
    ++draft->module_count;

    LOGD("crc: indexed %zu PT_LOAD range(s) from %s", added, path);
    return 0;
}

typedef struct box_crc_mapping_log_context {
    const box_crc_image_table_t *table;
    size_t *entries;
} box_crc_mapping_log_context_t;

static bool visit_module_mapping(const box_syscall_maps_entry_t *entry, void *context) {
    box_crc_mapping_log_context_t *log = (box_crc_mapping_log_context_t *)context;
    if (entry->path[0] != '/') {
        return true;
    }
    char stripped[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, stripped, sizeof(stripped));
    const char *name = box_syscall_basename_of(stripped);
    for (size_t i = 0; i < log->table->module_count; ++i) {
        if (strcmp(name, log->table->modules[i].name) != 0) {
            continue;
        }
        ++log->entries[i];
        LOGI("crc: maps %s [%#" PRIxPTR "-%#" PRIxPTR "] off=%#" PRIx64 " perm=%s path=%s",
             log->table->modules[i].name, entry->start, entry->end,
             (uint64_t)entry->offset, entry->perm, entry->path);
        break;
    }
    return true;
}

typedef struct box_crc_phdr_probe {
    const char *path;
    uintptr_t addr;
    bool found;
} box_crc_phdr_probe_t;

static int probe_phdr(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_crc_phdr_probe_t *probe = (box_crc_phdr_probe_t *)data;
    if (info == NULL || info->dlpi_name == NULL || probe == NULL) {
        return 0;
    }
    if (strcmp(info->dlpi_name, probe->path) != 0) {
        return 0;
    }
    probe->addr = (uintptr_t)info->dlpi_addr;
    probe->found = true;
    return 1;
}

static void log_module_mappings(void) {
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    size_t modules = table->module_count;
    if (modules == 0) {
        table_read_end(&view);
        return;
    }

    size_t entries[BOX_CRC_MAX_IMAGE_MODULES];
    size_t ranges_per_module[BOX_CRC_MAX_IMAGE_MODULES];
    memset(entries, 0, sizeof(entries));
    memset(ranges_per_module, 0, sizeof(ranges_per_module));
    for (size_t i = 0; i < table->range_count; ++i) {
        if (table->ranges[i].module < modules) {
            ++ranges_per_module[table->ranges[i].module];
        }
    }

    box_crc_mapping_log_context_t log;
    log.table = table;
    log.entries = entries;
    box_syscall_for_each_maps_entry(visit_module_mapping, &log);

    for (size_t i = 0; i < modules; ++i) {
        box_crc_phdr_probe_t probe;
        memset(&probe, 0, sizeof(probe));
        probe.path = table->modules[i].path;
        box_xdl_iterate(probe_phdr, &probe, XDL_FULL_PATHNAME);
        LOGI("crc: module %s: maps entries=%zu, ranges=%zu, maps base=%#" PRIxPTR
             ", phdr base=%#" PRIxPTR "%s",
             table->modules[i].name, entries[i], ranges_per_module[i], table->modules[i].base,
             probe.addr, probe.found ? "" : " (missing)");
        if (entries[i] > 1) {
            LOGW("crc: %s has %zu maps entries", table->modules[i].name, entries[i]);
        }
    }
    table_read_end(&view);
}

static bool pread_full(int fd, uint64_t offset, void *buffer, size_t length) {
    uint8_t *cursor = (uint8_t *)buffer;
    size_t done = 0;
    while (done < length) {
        long got = syscall(__NR_pread64, fd, cursor + done, length - done,
                           (off_t)(offset + done));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (got == 0) {
            return false;
        }
        done += (size_t)got;
    }
    return true;
}

static size_t first_range_after(const box_crc_image_table_t *table, uintptr_t address) {
    size_t lo = 0;
    size_t hi = table->range_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (table->ranges[mid].end <= address) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

static int range_compare(const void *lhs, const void *rhs) {
    const box_crc_image_range_t *a = (const box_crc_image_range_t *)lhs;
    const box_crc_image_range_t *b = (const box_crc_image_range_t *)rhs;
    if (a->begin < b->begin) {
        return -1;
    }
    if (a->begin > b->begin) {
        return 1;
    }
    return 0;
}

size_t box_crc_prepare_images(void) {
    if (box_crc_image_range_count() != 0) {
        return box_crc_image_range_count();
    }

    pthread_mutex_lock(&g_table_mutex);
    if (box_crc_image_range_count() != 0) {
        size_t count = box_crc_image_range_count();
        pthread_mutex_unlock(&g_table_mutex);
        return count;
    }

    box_crc_image_table_t *draft = &g_draft;
    memset(draft, 0, sizeof(*draft));
    box_crc_scan_state_t state;
    state.draft = draft;
    box_xdl_iterate(collect_module, &state, XDL_FULL_PATHNAME);

    if (draft->range_count == 0) {
        pthread_mutex_unlock(&g_table_mutex);
        return 0;
    }

    qsort(draft->ranges, draft->range_count, sizeof(draft->ranges[0]), range_compare);

    bool published = publish_table(draft);
    size_t result = published ? draft->range_count : box_crc_image_range_count();
    if (!published) {
        LOGW("crc: no free index buffer, publishing skipped");
    }
    size_t range_total = draft->range_count;
    size_t module_total = draft->module_count;
    pthread_mutex_unlock(&g_table_mutex);
    if (published) {
        LOGI("crc: %zu PT_LOAD range(s) prepared from %zu module(s)", range_total,
             module_total);
        log_module_mappings();
    }
    return result;
}

size_t box_crc_add_image_module(const char *path) {
    if (path == NULL || path[0] != '/') {
        return SIZE_MAX;
    }

    size_t existing = box_crc_find_image_module(path);
    if (existing != SIZE_MAX) {
        box_crc_ensure_image_container(existing);
        return existing;
    }

    int fd = raw_open_readonly(path);
    if (fd < 0) {
        return SIZE_MAX;
    }
    struct stat st;
    memset(&st, 0, sizeof(st));
    if (!raw_fstat(fd, &st) || st.st_size <= 0 ||
        (uint64_t)st.st_size > BOX_CRC_MAX_IMAGE_BYTES) {
        raw_close(fd);
        return SIZE_MAX;
    }
    size_t existing_identity = box_crc_find_image_module_by_identity((uint64_t)st.st_dev,
                                                                     (uint64_t)st.st_ino);
    if (existing_identity != SIZE_MAX) {
        raw_close(fd);
        box_crc_ensure_image_container(existing_identity);
        return existing_identity;
    }

    ElfW(Ehdr) eh;
    memset(&eh, 0, sizeof(eh));
    if (!pread_full(fd, 0, &eh, sizeof(eh)) || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
        eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_ident[EI_DATA] != ELFDATA2LSB ||
        eh.e_machine != EM_AARCH64 || (size_t)eh.e_phentsize != sizeof(ElfW(Phdr)) ||
        eh.e_phnum == 0 || eh.e_phnum > 128) {
        raw_close(fd);
        return SIZE_MAX;
    }
    size_t ph_size = (size_t)eh.e_phnum * sizeof(ElfW(Phdr));
    if ((uint64_t)eh.e_phoff > (uint64_t)st.st_size ||
        (uint64_t)ph_size > (uint64_t)st.st_size - (uint64_t)eh.e_phoff) {
        raw_close(fd);
        return SIZE_MAX;
    }

    ElfW(Phdr) phdrs[128];
    if (!pread_full(fd, (uint64_t)eh.e_phoff, phdrs, ph_size)) {
        raw_close(fd);
        return SIZE_MAX;
    }
    raw_close(fd);

    uintptr_t base = module_load_bias(path);
    if (base == 0) {
        return SIZE_MAX;
    }

    size_t module_index = SIZE_MAX;
    {
        pthread_mutex_lock(&g_table_mutex);

        size_t again = box_crc_find_image_module(path);
        if (again != SIZE_MAX) {
            pthread_mutex_unlock(&g_table_mutex);
            return again;
        }
        size_t duplicate = box_crc_find_image_module_by_identity((uint64_t)st.st_dev,
                                                                 (uint64_t)st.st_ino);
        if (duplicate != SIZE_MAX) {
            pthread_mutex_unlock(&g_table_mutex);
            return duplicate;
        }
        const box_crc_image_table_t *current = active_table();
        if (current->module_count >= BOX_CRC_MAX_IMAGE_MODULES) {
            LOGW("crc: module table full, %s not mirrored", path);
            pthread_mutex_unlock(&g_table_mutex);
            return SIZE_MAX;
        }

        box_crc_image_table_t *draft = &g_draft;
        memcpy(draft, current, sizeof(*draft));
        module_index = draft->module_count;
        size_t added = 0;
        for (size_t i = 0; i < (size_t)eh.e_phnum; ++i) {
            const ElfW(Phdr) *ph = &phdrs[i];
            if (ph->p_type != PT_LOAD || ph->p_memsz == 0 || ph->p_filesz == 0) {
                continue;
            }
            if (!range_in_bounds(base, ph)) {
                continue;
            }
            if ((uint64_t)ph->p_offset > (uint64_t)st.st_size ||
                (uint64_t)ph->p_filesz > (uint64_t)st.st_size - (uint64_t)ph->p_offset) {
                continue;
            }
            if (draft->range_count >= BOX_CRC_MAX_IMAGE_RANGES) {
                LOGW("crc: range table full, %s partially indexed", path);
                break;
            }
            box_crc_image_range_t *range = &draft->ranges[draft->range_count];
            range->begin = base + (uintptr_t)ph->p_vaddr;
            range->end = range->begin + (uintptr_t)ph->p_memsz;
            range->file_offset = (uintptr_t)ph->p_offset;
            range->file_size = (size_t)ph->p_filesz;
            range->module = module_index;
            range->writable = (ph->p_flags & PF_W) != 0;
            ++draft->range_count;
            ++added;
        }

        if (added == 0) {
            pthread_mutex_unlock(&g_table_mutex);
            return SIZE_MAX;
        }

        box_crc_image_module_t *module = &draft->modules[module_index];
        snprintf(module->name, sizeof(module->name), "%s", path_basename(path));
        snprintf(module->path, sizeof(module->path), "%s", path);
        module->base = base;
        module->file_size = (size_t)st.st_size;
        module->dev = (uint64_t)st.st_dev;
        module->ino = (uint64_t)st.st_ino;
        ++draft->module_count;

        size_t insert_from = draft->range_count - added;
        for (size_t it = insert_from; it < draft->range_count; ++it) {
            box_crc_image_range_t key = draft->ranges[it];
            size_t pos = it;
            while (pos != 0 && draft->ranges[pos - 1].begin > key.begin) {
                draft->ranges[pos] = draft->ranges[pos - 1];
                --pos;
            }
            draft->ranges[pos] = key;
        }

        if (!publish_table(draft)) {
            LOGW("crc: no free index buffer, %s not mirrored this round", path);
            pthread_mutex_unlock(&g_table_mutex);
            return SIZE_MAX;
        }
        LOGI("crc: mirroring %s (%zu PT_LOAD range(s), %zu module(s) total)", path, added,
             draft->module_count);
        pthread_mutex_unlock(&g_table_mutex);
    }

    if (!box_crc_ensure_image_container(module_index)) {
        LOGD("crc: image container for %s not ready yet", path);
    }
    return module_index;
}

size_t box_crc_image_generation(void) {
    return atomic_load_explicit(&g_generation, memory_order_acquire);
}

size_t box_crc_image_range_count(void) {
    box_crc_table_read_t view = table_read_begin();
    size_t count = view.table->range_count;
    table_read_end(&view);
    return count;
}

size_t box_crc_image_module_count(void) {
    box_crc_table_read_t view = table_read_begin();
    size_t count = view.table->module_count;
    table_read_end(&view);
    return count;
}

const box_crc_image_module_t *box_crc_image_module_at(size_t index) {
    const box_crc_image_table_t *table = active_table();
    if (index >= table->module_count) {
        return NULL;
    }
    return &table->modules[index];
}

bool box_crc_copy_image_module_path(size_t index, char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return false;
    }
    out[0] = '\0';
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    if (index >= table->module_count) {
        table_read_end(&view);
        return false;
    }
    size_t length = strnlen(table->modules[index].path, sizeof(table->modules[index].path));
    if (length == 0 || length >= capacity) {
        table_read_end(&view);
        return false;
    }
    memcpy(out, table->modules[index].path, length);
    out[length] = '\0';
    table_read_end(&view);
    return true;
}

bool box_crc_copy_image_module(size_t index, box_crc_image_module_t *out) {
    if (out == NULL) {
        return false;
    }
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    if (index >= table->module_count) {
        table_read_end(&view);
        return false;
    }
    memcpy(out, &table->modules[index], sizeof(*out));
    table_read_end(&view);
    return true;
}

bool box_crc_image_module_size_matches(uint64_t size, uint64_t slack) {
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (size == (uint64_t)table->modules[i].file_size + slack) {
            table_read_end(&view);
            return true;
        }
    }
    table_read_end(&view);
    return false;
}

bool box_crc_image_module_name_matches(const char *basename) {
    if (basename == NULL || basename[0] == '\0') {
        return false;
    }
    char first = basename[0];
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (table->modules[i].name[0] == first &&
            strcmp(table->modules[i].name, basename) == 0) {
            table_read_end(&view);
            return true;
        }
    }
    table_read_end(&view);
    return false;
}

const box_crc_image_range_t *box_crc_image_ranges(size_t *count) {
    const box_crc_image_table_t *table = active_table();
    if (count != NULL) {
        *count = table->range_count;
    }
    return table->range_count != 0 ? table->ranges : NULL;
}

size_t box_crc_copy_image_ranges(box_crc_image_range_t *out, size_t capacity) {
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    size_t count = table->range_count;
    if (out == NULL || capacity == 0) {
        table_read_end(&view);
        return count;
    }
    size_t copied = count < capacity ? count : capacity;
    if (copied != 0) {
        memcpy(out, table->ranges, copied * sizeof(box_crc_image_range_t));
    }
    table_read_end(&view);
    return copied;
}

size_t box_crc_find_image_module(const char *path) {
    if (path == NULL || path[0] != '/') {
        return SIZE_MAX;
    }
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (path_equals_module(path, table->modules[i].path)) {
            table_read_end(&view);
            return i;
        }
    }
    table_read_end(&view);
    return SIZE_MAX;
}

size_t box_crc_find_image_module_by_identity(uint64_t dev, uint64_t ino) {
    if (dev == 0 || ino == 0) {
        return SIZE_MAX;
    }
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (table->modules[i].dev == dev && table->modules[i].ino == ino) {
            table_read_end(&view);
            return i;
        }
    }
    table_read_end(&view);
    return SIZE_MAX;
}

void box_crc_image_reader_init(box_crc_image_reader_t *reader) {
    if (reader == NULL) {
        return;
    }
    reader->fd = -1;
}

void box_crc_image_reader_release(box_crc_image_reader_t *reader) {
    if (reader == NULL) {
        return;
    }
    if (reader->fd >= 0) {
        raw_close(reader->fd);
        reader->fd = -1;
    }
}

bool box_crc_image_reader_open(box_crc_image_reader_t *reader, size_t module_index) {
    if (reader == NULL) {
        return false;
    }
    box_crc_image_reader_release(reader);
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    if (module_index >= table->module_count) {
        table_read_end(&view);
        return false;
    }
    reader->fd = raw_open_readonly(table->modules[module_index].path);
    table_read_end(&view);
    return reader->fd >= 0;
}

bool box_crc_image_reader_read(box_crc_image_reader_t *reader, uint64_t offset, void *buffer,
                               size_t length) {
    if (reader == NULL) {
        return false;
    }
    if (buffer == NULL || length == 0) {
        return true;
    }
    if (reader->fd < 0) {
        return false;
    }
    return pread_full(reader->fd, offset, buffer, length);
}

bool box_crc_image_reader_is_open(const box_crc_image_reader_t *reader) {
    return reader != NULL && reader->fd >= 0;
}

int box_crc_image_reader_native_fd(const box_crc_image_reader_t *reader) {
    return reader != NULL ? reader->fd : -1;
}

bool box_crc_read_image_bytes(size_t module_index, uint64_t offset, void *buffer,
                              size_t length) {
    if (buffer == NULL || length == 0) {
        return true;
    }
    char path[PATH_MAX];
    {
        box_crc_table_read_t view = table_read_begin();
        const box_crc_image_table_t *table = view.table;
        if (module_index >= table->module_count) {
            table_read_end(&view);
            return false;
        }
        snprintf(path, sizeof(path), "%s", table->modules[module_index].path);
        table_read_end(&view);
    }

    int fd = raw_open_readonly(path);
    if (fd < 0) {
        return false;
    }
    bool ok = pread_full(fd, offset, buffer, length);
    raw_close(fd);
    return ok;
}

bool box_crc_touches_image(uintptr_t address, size_t length) {
    if (length == 0) {
        return false;
    }
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    size_t count = table->range_count;
    if (count == 0) {
        table_read_end(&view);
        return false;
    }
    uintptr_t end = address + length;
    if (end < address) {
        table_read_end(&view);
        return false;
    }
    for (size_t i = first_range_after(table, address); i < count; ++i) {
        if (table->ranges[i].begin >= end) {
            break;
        }
        if (address < table->ranges[i].end && !table->ranges[i].writable &&
            !box_crc_image_container_active(table->ranges[i].module)) {
            table_read_end(&view);
            return true;
        }
    }
    table_read_end(&view);
    return false;
}

void box_crc_sanitize_memory(uintptr_t address, void *buffer, size_t length) {
    if (buffer == NULL || length == 0) {
        return;
    }
    box_crc_table_read_t view = table_read_begin();
    const box_crc_image_table_t *table = view.table;
    size_t count = table->range_count;
    if (count == 0) {
        table_read_end(&view);
        return;
    }
    uintptr_t end = address + length;
    if (end < address) {
        table_read_end(&view);
        return;
    }

    size_t lo = first_range_after(table, address);

    box_crc_image_reader_t reader;
    box_crc_image_reader_init(&reader);
    size_t reader_module = SIZE_MAX;

    uint8_t *dst = (uint8_t *)buffer;
    for (size_t i = lo; i < count; ++i) {
        const box_crc_image_range_t *range = &table->ranges[i];
        if (range->begin >= end) {
            break;
        }
        if (range->writable) {
            continue;
        }
        if (box_crc_image_container_active(range->module)) {
            continue;
        }
        uintptr_t start = address > range->begin ? address : range->begin;
        uintptr_t stop = end < range->end ? end : range->end;
        if (start >= stop) {
            continue;
        }
        uintptr_t delta = start - range->begin;
        size_t available = 0;
        if (delta < (uintptr_t)range->file_size) {
            available = range->file_size - (size_t)delta;
        }
        size_t copy = (size_t)(stop - start);
        if (copy > available) {
            copy = available;
        }
        uint8_t *out = dst + (start - address);
        if (copy != 0) {
            if (reader_module != range->module) {
                reader_module = SIZE_MAX;
                if (box_crc_image_reader_open(&reader, range->module)) {
                    reader_module = range->module;
                }
            }
            if (reader_module == range->module) {
                box_crc_image_reader_read(&reader, (uint64_t)range->file_offset + delta, out,
                                          copy);
            }
        }
        if (copy < (size_t)(stop - start)) {
            memset(out + copy, 0, (size_t)(stop - start) - copy);
        }
    }

    box_crc_image_reader_release(&reader);
    table_read_end(&view);
}
