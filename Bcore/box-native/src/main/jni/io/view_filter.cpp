#include "view_filter.h"

#include <string.h>

#include <atomic>
#include <cstddef>

namespace box::io {
namespace {

std::atomic<FdStatFilter> g_fd_stat_filter{nullptr};
std::atomic<FdStatxFilter> g_fd_statx_filter{nullptr};
std::atomic<PathViewFilter> g_path_view_filter{nullptr};
std::atomic<DirentHideFilter> g_dirent_hide_filter{nullptr};

// 内核 linux_dirent64 布局。不能用 bionic 的 struct dirent：两者 d_name 偏移不同。
struct Dirent64Header {
    uint64_t d_ino;
    int64_t d_off;
    unsigned short d_reclen;
    unsigned char d_type;
};

// d_name 紧跟在 d_type 之后，即偏移 19。struct 的 sizeof 因尾部填充是 24，不能当偏移用。
constexpr size_t kDirent64NameOffset = 8 + 8 + 2 + 1;
// 内核保证 d_reclen 按 8 字节对齐，最短记录（单字符名字）是 24 字节。
constexpr size_t kDirent64MinRecord = 24;

static_assert(offsetof(Dirent64Header, d_type) + sizeof(unsigned char) ==
                      kDirent64NameOffset,
              "d_name immediately follows d_type");

}  // namespace

void set_fd_stat_filter(FdStatFilter filter) {
    g_fd_stat_filter.store(filter, std::memory_order_release);
}

void set_fd_statx_filter(FdStatxFilter filter) {
    g_fd_statx_filter.store(filter, std::memory_order_release);
}

void set_path_view_filter(PathViewFilter filter) {
    g_path_view_filter.store(filter, std::memory_order_release);
}

void set_dirent_hide_filter(DirentHideFilter filter) {
    g_dirent_hide_filter.store(filter, std::memory_order_release);
}

bool filter_fd_stat(int fd, struct stat *info) {
    if (info == nullptr) {
        return false;
    }
    const FdStatFilter filter = g_fd_stat_filter.load(std::memory_order_acquire);
    return filter != nullptr && filter(fd, info);
}

bool filter_fd_statx(int fd, struct statx *info) {
    if (info == nullptr) {
        return false;
    }
    const FdStatxFilter filter = g_fd_statx_filter.load(std::memory_order_acquire);
    return filter != nullptr && filter(fd, info);
}

const char *filter_path_view(const char *path) {
    if (path == nullptr) {
        return nullptr;
    }
    const PathViewFilter filter = g_path_view_filter.load(std::memory_order_acquire);
    return filter != nullptr ? filter(path) : nullptr;
}

bool dirent_hidden(const char *name) {
    if (name == nullptr) {
        return false;
    }
    const DirentHideFilter filter = g_dirent_hide_filter.load(std::memory_order_acquire);
    return filter != nullptr && filter(name);
}

size_t filter_dirent_buffer(void *buffer, size_t length) {
    if (buffer == nullptr || length < kDirent64MinRecord) {
        return length;
    }
    // readdir 必走这里，没注册过滤器时不能白多一次扫描。
    if (g_dirent_hide_filter.load(std::memory_order_acquire) == nullptr) {
        return length;
    }

    auto *base = static_cast<char *>(buffer);
    size_t read_offset = 0;
    size_t write_offset = 0;
    bool removed_any = false;

    while (read_offset + kDirent64MinRecord <= length) {
        const auto *header = reinterpret_cast<const Dirent64Header *>(base + read_offset);
        const size_t record = static_cast<size_t>(header->d_reclen);
        if (record < kDirent64MinRecord || read_offset + record > length) {
            // 记录不可信（内核不会给出这种值）：压缩过就只返回有效前缀。
            return removed_any ? write_offset : length;
        }

        // 名字必须压在记录边界内：填充未必是 NUL，当 C 串走会读进下一条记录。
        const char *name = base + read_offset + kDirent64NameOffset;
        const size_t name_space =
                static_cast<size_t>((base + read_offset + record) - name);
        // 文件名很少超过 255 字节，超长按「不隐藏」处理，不为它上堆。
        char bounded[256];
        bool hidden = false;
        if (name_space < sizeof(bounded)) {
            const size_t name_length = strnlen(name, name_space);
            if (name_length < sizeof(bounded)) {
                memcpy(bounded, name, name_length);
                bounded[name_length] = '\0';
                hidden = dirent_hidden(bounded);
            }
        }
        if (hidden) {
            removed_any = true;
        } else {
            if (write_offset != read_offset) {
                memmove(base + write_offset, base + read_offset, record);
            }
            write_offset += record;
        }
        read_offset += record;
    }

    // 尾部残留字节不属于任何记录，调用方按返回值截断即可。
    return removed_any ? write_offset : length;
}

}  // namespace box::io
