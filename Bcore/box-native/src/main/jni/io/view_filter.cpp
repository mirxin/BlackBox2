#include "view_filter.h"

#include <string.h>

#include <atomic>
#include <cstring>

namespace box::io {
namespace {

std::atomic<FdStatFilter> g_fd_stat_filter{nullptr};
std::atomic<FdStatxFilter> g_fd_statx_filter{nullptr};
std::atomic<PathViewFilter> g_path_view_filter{nullptr};
std::atomic<DirentHideFilter> g_dirent_hide_filter{nullptr};

// getdents64 的内核记录布局。刻意不用 bionic 的 struct dirent：后者的 d_name
// 偏移与内核版不同（多了 d_type 之后的填充），按它解析会读错名字。
struct Dirent64Header {
    uint64_t d_ino;
    int64_t d_off;
    unsigned short d_reclen;
    unsigned char d_type;
};
constexpr size_t kDirent64HeaderSize = 8 + 8 + 2 + 1;
// 内核保证 d_reclen 按 8 字节对齐，最短记录（单字符名字）是 24 字节。
constexpr size_t kDirent64MinRecord = 24;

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
    if (filter == nullptr) {
        return false;
    }
    return filter(fd, info);
}

bool filter_fd_statx(int fd, struct statx *info) {
    if (info == nullptr) {
        return false;
    }
    const FdStatxFilter filter = g_fd_statx_filter.load(std::memory_order_acquire);
    if (filter == nullptr) {
        return false;
    }
    return filter(fd, info);
}

const char *filter_path_view(const char *path) {
    if (path == nullptr) {
        return nullptr;
    }
    const PathViewFilter filter = g_path_view_filter.load(std::memory_order_acquire);
    if (filter == nullptr) {
        return nullptr;
    }
    return filter(path);
}

bool dirent_hidden(const char *name) {
    if (name == nullptr) {
        return false;
    }
    const DirentHideFilter filter = g_dirent_hide_filter.load(std::memory_order_acquire);
    if (filter == nullptr) {
        return false;
    }
    return filter(name);
}

size_t filter_dirent_buffer(void *buffer, size_t length) {
    if (buffer == nullptr || length < kDirent64MinRecord) {
        return length;
    }

    // 没有注册过滤器时完全不动缓冲：这是 readdir 的必经之路，不能白白多一次扫描。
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
            // 记录不可信（内核不会给出这种值）：已经压缩过就只返回有效前缀，
            // 否则原样返回整块。
            return removed_any ? write_offset : length;
        }

        // 名字必须压在记录边界内：d_reclen 是这条记录的总长，名字之后的填充字节
        // 未必是 NUL，直接把 d_name 当 C 串走会一路读到下一条记录里去。
        const char *name = base + read_offset + kDirent64HeaderSize;
        const char *record_end = base + read_offset + record;
        const size_t name_space = static_cast<size_t>(record_end - name);
        // 真实文件名很少超过 255 字节；超长的老实当成“不隐藏”，没必要为它上堆。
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

    if (!removed_any) {
        return length;
    }
    // 尾部残留字节不属于任何记录；调用方按返回值截断，不需要清零。
    return write_offset;
}

}  // namespace box::io
