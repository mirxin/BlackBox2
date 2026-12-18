#include "io/io.h"

#include <errno.h>
#include <stdatomic.h>
#include <stddef.h>
#include <string.h>

// ---------------------------------------------------------------------------
// 内核对象身份的视图修正（唯一注册者是 crc）
// ---------------------------------------------------------------------------

// C: 旧的 `std::atomic<Io::FdStatFilter> g_fd_stat_filter{nullptr}` 直接换成
//    `_Atomic(函数指针类型)`；读写顺序仍是 release / acquire。

static _Atomic(box_io_fd_stat_filter_t) g_fd_stat_filter = NULL;
static _Atomic(box_io_fd_statx_filter_t) g_fd_statx_filter = NULL;
static _Atomic(box_io_path_view_filter_t) g_path_view_filter = NULL;
static _Atomic(box_io_dirent_hide_filter_t) g_dirent_hide_filter = NULL;

// 内核 linux_dirent64 布局（不能用 bionic 的 struct dirent：d_name 偏移不同）。
typedef struct dirent64_header {
    uint64_t d_ino;
    int64_t d_off;
    unsigned short d_reclen;
    unsigned char d_type;
} box_io_dirent64_header_t;

// d_name 紧随 d_type = 偏移 19。sizeof 因尾部填充是 24，不能当偏移用。
#define BOX_IO_DIRENT64_NAME_OFFSET (8 + 8 + 2 + 1)
#define BOX_IO_DIRENT64_MIN_RECORD 24

// C: 旧实现是 static_assert(offsetof(...) + sizeof(unsigned char) == kDirent64NameOffset)。
_Static_assert(offsetof(box_io_dirent64_header_t, d_type) + sizeof(unsigned char) ==
                       BOX_IO_DIRENT64_NAME_OFFSET,
               "d_name immediately follows d_type");

static bool dirent_hidden(const char *name) {
    if (name == NULL) {
        return false;
    }
    box_io_dirent_hide_filter_t filter =
            atomic_load_explicit(&g_dirent_hide_filter, memory_order_acquire);
    return filter != NULL && filter(name);
}

void box_io_set_fd_stat_filter(box_io_fd_stat_filter_t filter) {
    atomic_store_explicit(&g_fd_stat_filter, filter, memory_order_release);
}

void box_io_set_fd_statx_filter(box_io_fd_statx_filter_t filter) {
    atomic_store_explicit(&g_fd_statx_filter, filter, memory_order_release);
}

void box_io_set_path_view_filter(box_io_path_view_filter_t filter) {
    atomic_store_explicit(&g_path_view_filter, filter, memory_order_release);
}

void box_io_set_dirent_hide_filter(box_io_dirent_hide_filter_t filter) {
    atomic_store_explicit(&g_dirent_hide_filter, filter, memory_order_release);
}

bool box_io_filter_fd_stat(int fd, struct stat *info) {
    if (info == NULL) {
        return false;
    }
    const int saved_errno = errno;
    box_io_fd_stat_filter_t filter =
            atomic_load_explicit(&g_fd_stat_filter, memory_order_acquire);
    const bool filtered = filter != NULL && filter(fd, info);
    errno = saved_errno;
    return filtered;
}

bool box_io_filter_fd_statx(int fd, struct statx *info) {
    if (info == NULL) {
        return false;
    }
    const int saved_errno = errno;
    box_io_fd_statx_filter_t filter =
            atomic_load_explicit(&g_fd_statx_filter, memory_order_acquire);
    const bool filtered = filter != NULL && filter(fd, info);
    errno = saved_errno;
    return filtered;
}

const char *box_io_filter_path_view(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const int saved_errno = errno;
    box_io_path_view_filter_t filter =
            atomic_load_explicit(&g_path_view_filter, memory_order_acquire);
    const char *view = filter != NULL ? filter(path) : NULL;
    errno = saved_errno;
    return view;
}

size_t box_io_filter_dirent_buffer(void *buffer, size_t length) {
    if (buffer == NULL || length < BOX_IO_DIRENT64_MIN_RECORD) {
        return length;
    }
    if (atomic_load_explicit(&g_dirent_hide_filter, memory_order_acquire) == NULL) {
        return length;
    }

    char *base = (char *)buffer;
    size_t read_offset = 0;
    size_t write_offset = 0;
    bool removed_any = false;

    while (read_offset + BOX_IO_DIRENT64_MIN_RECORD <= length) {
        // C: 旧的 reinterpret_cast 换成显式 C 强转。
        const box_io_dirent64_header_t *header =
                (const box_io_dirent64_header_t *)(base + read_offset);
        const size_t record = (size_t)header->d_reclen;
        if (record < BOX_IO_DIRENT64_MIN_RECORD || read_offset + record > length) {
            return removed_any ? write_offset : length;
        }

        // 名字压在记录边界内：填充未必是 NUL，当 C 串走会读进下一条记录。
        const char *name = base + read_offset + BOX_IO_DIRENT64_NAME_OFFSET;
        const size_t name_space = (size_t)((base + read_offset + record) - name);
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

    return removed_any ? write_offset : length;
}
