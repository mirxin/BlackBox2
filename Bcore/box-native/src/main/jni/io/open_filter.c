#include "io/io.h"

#include <errno.h>
#include <stdatomic.h>

// C: 旧的 `std::atomic<Io::OpenPathFilter> g_open_path_filter{nullptr}` 换成
//    `_Atomic(函数指针类型)`，读写顺序仍是 release / acquire。

static _Atomic(box_io_open_path_filter_t) g_open_path_filter = NULL;

void box_io_set_open_path_filter(box_io_open_path_filter_t filter) {
    atomic_store_explicit(&g_open_path_filter, filter, memory_order_release);
}

const char *box_io_filter_open_path(const char *path, int flags) {
    if (path == NULL) {
        return path;
    }
    const int saved_errno = errno;
    box_io_open_path_filter_t filter =
            atomic_load_explicit(&g_open_path_filter, memory_order_acquire);
    if (filter == NULL) {
        errno = saved_errno;
        return path;
    }
    const char *replaced = filter(path, flags);
    errno = saved_errno;
    return replaced != NULL ? replaced : path;
}
