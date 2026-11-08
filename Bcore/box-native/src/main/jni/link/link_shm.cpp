// 共享内存数据面的实现。设计说明见 link_shm.h。
//
// 区域布局（两端同一份头文件，所以偏移是编译期常量）：
//   0x0000  magic        uint32
//   0x0004  version      uint32
//   0x0008  capacity     uint32
//   0x000C  reserved     uint32
//   0x0010  head         uint32  生产者发布位置（自由递增计数）
//   0x0014  tail         uint32  消费者已消费位置（自由递增计数）
//   0x0018  recordCount  uint64  累计记录数，仅用于诊断
//   0x1000  data[]
//
// head/tail 是自由递增的 uint32，真实下标 = value & (capacity - 1)。用自由递增
// 计数而不是回绕下标，是为了区分「空」和「满」（capacity 正好是 2 的幂）。
//
// 同步用 __atomic 内建的 acquire/release，不用 PTHREAD_PROCESS_SHARED 互斥量：
// 单生产者单消费者不需要锁，而 bionic 的 robust mutex 在低版本上与跨进程组合
// 有不少坑（进程被杀后 owner-died 处理不一致）。

#include "link_shm.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "link_protocol.h"
#include "log.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif

// NDK 不提供 linux/ashmem.h（它是内核 UAPI 头里被裁剪掉的），这里按 AOSP 的
// system/core/libcutils/ashmem-dev.c 里同样的方式自行定义。
#define __ASHMEMIOC 0x77
#define ASHMEM_SET_NAME _IOW(__ASHMEMIOC, 1, char[256])
#define ASHMEM_SET_SIZE _IOW(__ASHMEMIOC, 3, size_t)

namespace box::link::shm
{
    // 区域句柄。定义放在辅助函数之前，因为下面几个 __atomic 辅助函数要访问它的
    // 成员（base/data）。
    struct Region
    {
        void *base = nullptr;
        size_t length = 0;
        int fd = -1;
        bool owner = false;
        uint8_t *data = nullptr;
    };

    namespace
    {

        constexpr uint32_t kMagic = 0x4C4E4B31; // 'LNK1'
        constexpr uint32_t kRegionVersion = 1;

        constexpr size_t kOffsetMagic = 0;
        constexpr size_t kOffsetVersion = 4;
        constexpr size_t kOffsetCapacity = 8;
        constexpr size_t kOffsetHead = 16;
        constexpr size_t kOffsetTail = 20;
        constexpr size_t kOffsetRecordCount = 24;

        // memfd_create 直到 API 30 才有 libc 包装，而 minSdk 是 23，所以一律走
        // syscall。__NR_memfd_create 在 arm64/x86_64 上都是 279。
        int create_memfd(const char *name)
        {
            const long result = syscall(__NR_memfd_create, name, static_cast<unsigned int>(MFD_CLOEXEC));
            if (result < 0)
            {
                return -1;
            }
            return static_cast<int>(result);
        }

        // 低版本内核没有 memfd，退回 ashmem（Android 上一直可用，直到 API 30 后
        // 被 memfd 取代，但 /dev/ashmem 仍长期保留兼容）。
        int create_ashmem(const char *name, size_t size)
        {
            const int fd = open("/dev/ashmem", O_RDWR | O_CLOEXEC);
            if (fd < 0)
            {
                return -1;
            }
            char region_name[256] = {};
            copy_truncated(region_name, sizeof(region_name), name);
            if (ioctl(fd, ASHMEM_SET_NAME, region_name) != 0)
            {
                close(fd);
                return -1;
            }
            if (ioctl(fd, ASHMEM_SET_SIZE, size) != 0)
            {
                close(fd);
                return -1;
            }
            return fd;
        }

        int create_region_fd(const char *name, size_t size)
        {
            int fd = create_memfd(name);
            if (fd >= 0)
            {
                if (ftruncate(fd, static_cast<off_t>(size)) != 0)
                {
                    close(fd);
                    return -1;
                }
                return fd;
            }
            return create_ashmem(name, size);
        }

        uint32_t load_u32(const Region *region, size_t offset)
        {
            auto *slot = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(region->base) + offset);
            return __atomic_load_n(slot, __ATOMIC_ACQUIRE);
        }

        void store_u32(Region *region, size_t offset, uint32_t value)
        {
            auto *slot = reinterpret_cast<uint32_t *>(static_cast<uint8_t *>(region->base) + offset);
            __atomic_store_n(slot, value, __ATOMIC_RELEASE);
        }

        void bump_record_count(Region *region)
        {
            auto *slot =
                    reinterpret_cast<uint64_t *>(static_cast<uint8_t *>(region->base) + kOffsetRecordCount);
            __atomic_add_fetch(slot, 1, __ATOMIC_RELAXED);
        }

    } // namespace

    Region *create()
    {
        const int fd = create_region_fd("blackbox.link.region", kRegionSize);
        if (fd < 0)
        {
            LOGW("link-shm: unable to create a shared region (%d)", errno);
            return nullptr;
        }
        void *base = mmap(nullptr, kRegionSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (base == MAP_FAILED)
        {
            LOGW("link-shm: unable to map the shared region (%d)", errno);
            close(fd);
            return nullptr;
        }
        auto *region = new Region();
        region->base = base;
        region->length = kRegionSize;
        region->fd = fd;
        region->owner = true;
        region->data = static_cast<uint8_t *>(base) + kRegionHeaderSize;

        store_u32(region, kOffsetMagic, kMagic);
        store_u32(region, kOffsetVersion, kRegionVersion);
        store_u32(region, kOffsetCapacity, static_cast<uint32_t>(kRegionCapacity));
        store_u32(region, kOffsetHead, 0);
        store_u32(region, kOffsetTail, 0);
        return region;
    }

    Region *attach(int fd)
    {
        if (fd < 0)
        {
            return nullptr;
        }
        // 对端的发送区在我们这边同样要可写：head 由对端推进，tail 由我们推进，
        // 而两者在同一个映射里。
        void *base = mmap(nullptr, kRegionSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (base == MAP_FAILED)
        {
            LOGW("link-shm: unable to map the peer region (%d)", errno);
            return nullptr;
        }
        auto *region = new Region();
        region->base = base;
        region->length = kRegionSize;
        region->fd = -1; // mmap 已经持有自己的引用，不需要保留 fd
        region->owner = false;
        region->data = static_cast<uint8_t *>(base) + kRegionHeaderSize;

        if (load_u32(region, kOffsetMagic) != kMagic ||
            load_u32(region, kOffsetVersion) != kRegionVersion ||
            load_u32(region, kOffsetCapacity) != static_cast<uint32_t>(kRegionCapacity))
        {
            LOGW("link-shm: the peer region does not match this protocol version");
            munmap(base, kRegionSize);
            delete region;
            // 失败时一律不关 fd：调用方还要自己关，两处都关会对同一编号关两次
            // （中间只要有人 open 过就会误关别人的 fd）。成功路径才接管所有权。
            return nullptr;
        }
        close(fd);
        return region;
    }

    void destroy(Region *region)
    {
        if (region == nullptr)
        {
            return;
        }
        if (region->base != nullptr)
        {
            munmap(region->base, region->length);
        }
        if (region->fd >= 0)
        {
            close(region->fd);
        }
        delete region;
    }

    int fd_of(Region *region)
    {
        return region != nullptr ? region->fd : -1;
    }

    bool write_record(Region *region, const uint8_t *data, size_t size)
    {
        if (region == nullptr || data == nullptr || !region->owner)
        {
            // 只有所有者能写自己的发送区；对端映射进来的那块只读语义上归对方写。
            return false;
        }
        if (size == 0 || size > kRegionMaxRecord)
        {
            return false;
        }
        const uint32_t head = load_u32(region, kOffsetHead);
        const uint32_t tail = load_u32(region, kOffsetTail);
        const uint32_t used = head - tail;
        const uint32_t needed = static_cast<uint32_t>(size + 4);
        if (static_cast<size_t>(used) + needed > kRegionCapacity)
        {
            return false; // 满：调用方退回内联
        }

        const size_t mask = kRegionCapacity - 1;
        size_t position = static_cast<size_t>(head) & mask;
        // 先写长度，再写内容，中间可能跨越环尾，分两段拷贝。
        const uint32_t length = static_cast<uint32_t>(size);
        for (size_t i = 0; i < 4; ++i)
        {
            region->data[(position + i) & mask] = reinterpret_cast<const uint8_t *>(&length)[i];
        }
        for (size_t i = 0; i < size; ++i)
        {
            region->data[(position + 4 + i) & mask] = data[i];
        }
        // release：保证上面的内容写在 head 推进之前对消费者可见。
        store_u32(region, kOffsetHead, head + needed);
        bump_record_count(region);
        return true;
    }

    bool read_record(Region *region, std::vector<uint8_t> *out)
    {
        if (region == nullptr || out == nullptr)
        {
            return false;
        }
        const uint32_t head = load_u32(region, kOffsetHead);
        const uint32_t tail = load_u32(region, kOffsetTail);
        if (head == tail)
        {
            return false;
        }
        const size_t mask = kRegionCapacity - 1;
        size_t position = static_cast<size_t>(tail) & mask;
        uint32_t length = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            reinterpret_cast<uint8_t *>(&length)[i] = region->data[(position + i) & mask];
        }
        if (length > kRegionMaxRecord)
        {
            // 数据被写坏了：放弃整个缓冲，重新对齐到 head。
            LOGW("link-shm: corrupt record length %u; resetting the ring", length);
            store_u32(region, kOffsetTail, head);
            return false;
        }
        out->resize(length);
        for (size_t i = 0; i < length; ++i)
        {
            (*out)[i] = region->data[(position + 4 + i) & mask];
        }
        // release：保证读完之后才让生产者看到 tail 前进（可以复用这段空间）。
        store_u32(region, kOffsetTail, tail + length + 4);
        return true;
    }

} // namespace box::link::shm
