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
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "log.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

#define __ASHMEMIOC 0x77
#define ASHMEM_SET_NAME _IOW(__ASHMEMIOC, 1, char[256])
#define ASHMEM_SET_SIZE _IOW(__ASHMEMIOC, 3, size_t)

#define BOX_LINK_SHM_MAGIC 0x4C4E4B31u
#define BOX_LINK_SHM_REGION_VERSION 1u

#define BOX_LINK_SHM_OFFSET_MAGIC 0u
#define BOX_LINK_SHM_OFFSET_VERSION 4u
#define BOX_LINK_SHM_OFFSET_CAPACITY 8u
#define BOX_LINK_SHM_OFFSET_HEAD 16u
#define BOX_LINK_SHM_OFFSET_TAIL 20u
#define BOX_LINK_SHM_OFFSET_RECORD_COUNT 24u

struct box_link_shm_region {
    void *base;
    size_t length;
    int fd;
    bool owner;
    uint8_t *data;
};

static int create_memfd(const char *name) {
    const long result = syscall(__NR_memfd_create, name, (unsigned int)MFD_CLOEXEC);
    if (result < 0) {
        return -1;
    }
    return (int)result;
}

static int create_ashmem(const char *name, size_t size) {
    const int fd = open("/dev/ashmem", O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    char region_name[256] = {0};
    box_link_copy_truncated(region_name, sizeof(region_name), name);
    if (ioctl(fd, ASHMEM_SET_NAME, region_name) != 0) {
        close(fd);
        return -1;
    }
    if (ioctl(fd, ASHMEM_SET_SIZE, size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int create_region_fd(const char *name, size_t size) {
    const int fd = create_memfd(name);
    if (fd >= 0) {
        if (ftruncate(fd, (off_t)size) != 0) {
            close(fd);
            return -1;
        }
        return fd;
    }
    return create_ashmem(name, size);
}

static uint32_t load_u32(const box_link_shm_region_t *region, size_t offset) {
    uint32_t *slot = (uint32_t *)((uint8_t *)region->base + offset);
    return atomic_load_explicit((_Atomic(uint32_t) *)slot, memory_order_acquire);
}

static void store_u32(box_link_shm_region_t *region, size_t offset, uint32_t value) {
    uint32_t *slot = (uint32_t *)((uint8_t *)region->base + offset);
    atomic_store_explicit((_Atomic(uint32_t) *)slot, value, memory_order_release);
}

static void bump_record_count(box_link_shm_region_t *region) {
    uint64_t *slot = (uint64_t *)((uint8_t *)region->base + BOX_LINK_SHM_OFFSET_RECORD_COUNT);
    atomic_fetch_add_explicit((_Atomic(uint64_t) *)slot, 1, memory_order_relaxed);
}

static void ring_write(box_link_shm_region_t *region, size_t position, const uint8_t *source,
                       size_t length) {
    const size_t capacity = BOX_LINK_REGION_CAPACITY;
    const size_t first = capacity - position < length ? capacity - position : length;
    memcpy(region->data + position, source, first);
    if (length > first) {
        memcpy(region->data, source + first, length - first);
    }
}

static void ring_read(const box_link_shm_region_t *region, size_t position, uint8_t *target,
                      size_t length) {
    const size_t capacity = BOX_LINK_REGION_CAPACITY;
    const size_t first = capacity - position < length ? capacity - position : length;
    memcpy(target, region->data + position, first);
    if (length > first) {
        memcpy(target + first, region->data, length - first);
    }
}

box_link_shm_region_t *box_link_shm_create(void) {
    const int fd = create_region_fd("blackbox.link.region", BOX_LINK_REGION_SIZE);
    if (fd < 0) {
        LOGW("link-shm: unable to create a shared region (%d)", errno);
        return NULL;
    }
    void *base = mmap(NULL, BOX_LINK_REGION_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
        LOGW("link-shm: unable to map the shared region (%d)", errno);
        close(fd);
        return NULL;
    }
    box_link_shm_region_t *region =
            (box_link_shm_region_t *)calloc(1, sizeof(box_link_shm_region_t));
    if (region == NULL) {
        munmap(base, BOX_LINK_REGION_SIZE);
        close(fd);
        return NULL;
    }
    region->base = base;
    region->length = BOX_LINK_REGION_SIZE;
    region->fd = fd;
    region->owner = true;
    region->data = (uint8_t *)base + BOX_LINK_REGION_HEADER_SIZE;

    store_u32(region, BOX_LINK_SHM_OFFSET_MAGIC, BOX_LINK_SHM_MAGIC);
    store_u32(region, BOX_LINK_SHM_OFFSET_VERSION, BOX_LINK_SHM_REGION_VERSION);
    store_u32(region, BOX_LINK_SHM_OFFSET_CAPACITY, (uint32_t)BOX_LINK_REGION_CAPACITY);
    store_u32(region, BOX_LINK_SHM_OFFSET_HEAD, 0);
    store_u32(region, BOX_LINK_SHM_OFFSET_TAIL, 0);
    return region;
}

box_link_shm_region_t *box_link_shm_attach(int fd) {
    if (fd < 0) {
        return NULL;
    }
    struct stat info;
    if (fstat(fd, &info) != 0 || info.st_size < 0 ||
        (uint64_t)info.st_size < (uint64_t)BOX_LINK_REGION_SIZE) {
        LOGW("link-shm: the peer region fd is too small or invalid");
        return NULL;
    }
    void *base = mmap(NULL, BOX_LINK_REGION_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
        LOGW("link-shm: unable to map the peer region (%d)", errno);
        return NULL;
    }
    box_link_shm_region_t *region =
            (box_link_shm_region_t *)calloc(1, sizeof(box_link_shm_region_t));
    if (region == NULL) {
        munmap(base, BOX_LINK_REGION_SIZE);
        return NULL;
    }
    region->base = base;
    region->length = BOX_LINK_REGION_SIZE;
    region->fd = -1;
    region->owner = false;
    region->data = (uint8_t *)base + BOX_LINK_REGION_HEADER_SIZE;

    if (load_u32(region, BOX_LINK_SHM_OFFSET_MAGIC) != BOX_LINK_SHM_MAGIC ||
        load_u32(region, BOX_LINK_SHM_OFFSET_VERSION) != BOX_LINK_SHM_REGION_VERSION ||
        load_u32(region, BOX_LINK_SHM_OFFSET_CAPACITY) != (uint32_t)BOX_LINK_REGION_CAPACITY) {
        LOGW("link-shm: the peer region does not match this protocol version");
        munmap(base, BOX_LINK_REGION_SIZE);
        free(region);
        return NULL;
    }
    close(fd);
    return region;
}

void box_link_shm_destroy(box_link_shm_region_t *region) {
    if (region == NULL) {
        return;
    }
    if (region->base != NULL) {
        munmap(region->base, region->length);
    }
    if (region->fd >= 0) {
        close(region->fd);
    }
    free(region);
}

int box_link_shm_fd_of(box_link_shm_region_t *region) {
    return region != NULL ? region->fd : -1;
}

bool box_link_shm_write_record(box_link_shm_region_t *region, const uint8_t *data, size_t size) {
    if (region == NULL || data == NULL || !region->owner) {
        return false;
    }
    if (size == 0 || size > BOX_LINK_REGION_MAX_RECORD) {
        return false;
    }
    const uint32_t head = load_u32(region, BOX_LINK_SHM_OFFSET_HEAD);
    const uint32_t tail = load_u32(region, BOX_LINK_SHM_OFFSET_TAIL);
    const uint32_t used = head - tail;
    const uint32_t needed = (uint32_t)(size + 4);
    if ((size_t)used + needed > BOX_LINK_REGION_CAPACITY) {
        return false;
    }

    const size_t mask = BOX_LINK_REGION_CAPACITY - 1;
    const size_t position = (size_t)head & mask;
    const uint32_t length = (uint32_t)size;
    const uint8_t prefix[4] = {
            (uint8_t)(length & 0xFF),
            (uint8_t)((length >> 8) & 0xFF),
            (uint8_t)((length >> 16) & 0xFF),
            (uint8_t)((length >> 24) & 0xFF),
    };
    ring_write(region, position, prefix, sizeof(prefix));
    ring_write(region, (position + 4) & mask, data, size);
    store_u32(region, BOX_LINK_SHM_OFFSET_HEAD, head + needed);
    bump_record_count(region);
    return true;
}

bool box_link_shm_read_record(box_link_shm_region_t *region, box_buf_t *out) {
    if (region == NULL || out == NULL) {
        return false;
    }
    const uint32_t head = load_u32(region, BOX_LINK_SHM_OFFSET_HEAD);
    const uint32_t tail = load_u32(region, BOX_LINK_SHM_OFFSET_TAIL);
    if (head == tail) {
        return false;
    }
    const size_t mask = BOX_LINK_REGION_CAPACITY - 1;
    const size_t position = (size_t)tail & mask;
    uint8_t prefix[4];
    ring_read(region, position, prefix, sizeof(prefix));
    const uint32_t length = (uint32_t)prefix[0] | ((uint32_t)prefix[1] << 8) |
                            ((uint32_t)prefix[2] << 16) | ((uint32_t)prefix[3] << 24);
    if (length == 0 || length > BOX_LINK_REGION_MAX_RECORD) {
        LOGW("link-shm: corrupt record length %u; resetting the ring", length);
        store_u32(region, BOX_LINK_SHM_OFFSET_TAIL, head);
        return false;
    }
    box_buf_reset(out);
    if (!box_buf_reserve(out, (size_t)length)) {
        return false;
    }
    ring_read(region, (position + 4) & mask, out->data, (size_t)length);
    out->size = (size_t)length;
    store_u32(region, BOX_LINK_SHM_OFFSET_TAIL, tail + length + 4);
    return true;
}
