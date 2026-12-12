// 共享内存数据面的实现。布局（两端同一份头文件，所以偏移是编译期常量）：
//
//   0x0000  magic        uint32
//   0x0004  version      uint32
//   0x0008  capacity     uint32
//   0x000C  reserved     uint32
//   0x0010  head         uint32  生产者发布位置（自由递增计数）
//   0x0014  tail         uint32  消费者已消费位置（自由递增计数）
//   0x0018  recordCount  uint64  累计记录数，仅用于诊断
//   0x1000  data[]
//
// head/tail 是自由递增的 uint32，真实下标 = value & (capacity - 1)。用自由递增计数
// 而不是回绕下标，是为了区分「空」和「满」（capacity 正好是 2 的幂）。
//
// 同步用 __atomic 内建的 acquire/release，不用 PTHREAD_PROCESS_SHARED 互斥量：
// 单生产者单消费者不需要锁，而 bionic 的 robust mutex 在低版本上与跨进程组合有
// 不少坑（进程被杀后 owner-died 处理不一致）。

#include "link/link.h"

#include <errno.h>
#include <fcntl.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "log.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

// NDK 不提供 linux/ashmem.h（内核 UAPI 头里被裁剪了），按 AOSP 的
// system/core/libcutils/ashmem-dev.c 同样的方式自行定义。
#define __ASHMEMIOC 0x77
#define ASHMEM_SET_NAME _IOW(__ASHMEMIOC, 1, char[256])
#define ASHMEM_SET_SIZE _IOW(__ASHMEMIOC, 3, size_t)

#define BOX_LINK_SHM_MAGIC 0x4C4E4B31u  // 'LNK1'
#define BOX_LINK_SHM_REGION_VERSION 1u

// 头部字段的字节偏移。定长线格式，改这里等于改 ABI：两端必须同时更新。
#define BOX_LINK_SHM_OFFSET_MAGIC 0u
#define BOX_LINK_SHM_OFFSET_VERSION 4u
#define BOX_LINK_SHM_OFFSET_CAPACITY 8u
#define BOX_LINK_SHM_OFFSET_HEAD 16u
#define BOX_LINK_SHM_OFFSET_TAIL 20u
#define BOX_LINK_SHM_OFFSET_RECORD_COUNT 24u

// C: 旧实现是 Link::Shm::Region（class 内嵌定义，只在 .cpp 里可见）。C 契约把它变成
//    不透明类型 box_link_shm_region_t（link.h 里只有前置声明），布局就定义在这里 ——
//    与旧实现字段一一对应，语义不变。
struct box_link_shm_region {
    void *base;
    size_t length;
    int fd;
    bool owner;
    uint8_t *data;
};

// memfd_create 直到 API 30 才有 libc 包装，而 minSdk 是 23，所以一律走 syscall。
static int create_memfd(const char *name) {
    const long result = syscall(__NR_memfd_create, name, (unsigned int)MFD_CLOEXEC);
    if (result < 0) {
        return -1;
    }
    return (int)result;
}

// 低版本内核没有 memfd，退回 ashmem（Android 上一直可用）。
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
    // C: 旧实现是 __atomic_load_n(slot, __ATOMIC_ACQUIRE)；C 里用 stdatomic 的
    //    atomic_load_explicit + memory_order_acquire，内存序完全相同。
    return atomic_load_explicit((_Atomic(uint32_t) *)slot, memory_order_acquire);
}

static void store_u32(box_link_shm_region_t *region, size_t offset, uint32_t value) {
    uint32_t *slot = (uint32_t *)((uint8_t *)region->base + offset);
    // release：保证前面的数据写在计数器推进之前对消费者可见。
    atomic_store_explicit((_Atomic(uint32_t) *)slot, value, memory_order_release);
}

static void bump_record_count(box_link_shm_region_t *region) {
    uint64_t *slot = (uint64_t *)((uint8_t *)region->base + BOX_LINK_SHM_OFFSET_RECORD_COUNT);
    atomic_fetch_add_explicit((_Atomic(uint64_t) *)slot, 1, memory_order_relaxed);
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
    // C: 旧实现是 new Region()（成员有默认初值）；C 里用 calloc 得到全零，再逐字段
    //    赋值，起点与旧实现一致（base=nullptr/length=0/fd=-1/owner=false/data=nullptr
    //    之后立刻被覆盖）。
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
    // 对端的发送区在我们这边同样要可写：head 由对端推进，tail 由我们推进，而两者在
    // 同一个映射里。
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
    region->fd = -1; // mmap 已经持有自己的引用，不需要保留 fd
    region->owner = false;
    region->data = (uint8_t *)base + BOX_LINK_REGION_HEADER_SIZE;

    if (load_u32(region, BOX_LINK_SHM_OFFSET_MAGIC) != BOX_LINK_SHM_MAGIC ||
        load_u32(region, BOX_LINK_SHM_OFFSET_VERSION) != BOX_LINK_SHM_REGION_VERSION ||
        load_u32(region, BOX_LINK_SHM_OFFSET_CAPACITY) != (uint32_t)BOX_LINK_REGION_CAPACITY) {
        LOGW("link-shm: the peer region does not match this protocol version");
        munmap(base, BOX_LINK_REGION_SIZE);
        free(region);
        // 失败时一律不关 fd：调用方还要自己关，两处都关会对同一编号关两次（中间只要
        // 有人 open 过就会误关别人的 fd）。成功路径才接管所有权。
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
    // C: 旧实现是 delete region（析构函数里会再 close 一次 fd，但那时 fd 已被置成
    //    -1）；C 里显式 munmap + close + free，顺序与旧析构一致。
    free(region);
}

int box_link_shm_fd_of(box_link_shm_region_t *region) {
    return region != NULL ? region->fd : -1;
}

bool box_link_shm_write_record(box_link_shm_region_t *region, const uint8_t *data, size_t size) {
    // 只有所有者能写自己的发送区；对端映射进来的那块语义上归对方写。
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
        return false; // 满：调用方退回内联
    }

    const size_t mask = BOX_LINK_REGION_CAPACITY - 1;
    const size_t position = (size_t)head & mask;
    // 先写长度再写内容，中间可能跨越环尾，逐字节按掩码取模。
    const uint32_t length = (uint32_t)size;
    for (size_t i = 0; i < 4; ++i) {
        region->data[(position + i) & mask] = ((const uint8_t *)&length)[i];
    }
    for (size_t i = 0; i < size; ++i) {
        region->data[(position + 4 + i) & mask] = data[i];
    }
    // release：保证上面的内容写在 head 推进之前对消费者可见。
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
    uint32_t length = 0;
    for (size_t i = 0; i < 4; ++i) {
        ((uint8_t *)&length)[i] = region->data[(position + i) & mask];
    }
    if (length > BOX_LINK_REGION_MAX_RECORD) {
        // 数据被写坏了：放弃整个缓冲，重新对齐到 head。
        LOGW("link-shm: corrupt record length %u; resetting the ring", length);
        store_u32(region, BOX_LINK_SHM_OFFSET_TAIL, head);
        return false;
    }
    // C: 旧实现是 out->resize(length) 之后逐字节赋值；C 里先 reset 再 append 一段
    //    length 字节的零区，行为等价于 resize 后立刻被覆盖（失败路径返回 false）。
    box_buf_reset(out);
    if (length > 0) {
        if (!box_buf_reserve(out, (size_t)length)) {
            return false;
        }
        for (size_t i = 0; i < length; ++i) {
            out->data[i] = region->data[(position + 4 + i) & mask];
        }
        out->size = (size_t)length;
    }
    // release：保证读完之后才让生产者看到 tail 前进（可以复用这段空间）。
    store_u32(region, BOX_LINK_SHM_OFFSET_TAIL, tail + length + 4);
    return true;
}
