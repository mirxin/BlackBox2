#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 目录枚举：把 opendir/scandir 的路径也映射到虚拟目录，让 readdir 得到的目录项
// 与后续 open/stat 的重定向视图保持一致。
namespace box::io {
namespace {

using DirentFilter = int (*)(const struct dirent *);
using DirentCompare = int (*)(const struct dirent **, const struct dirent **);

// qsort 需要一个 (const void*, const void*) 比较器。直接 cast 函数指针在 C++ 里是
// 未定义行为（C++23 之前连转换都不允许），虽然在 AArch64 上 ABI 恰好一致。这里用
// 一个真正的转发函数，把比较器指针放进线程局部的槽里——scandir 不会并发重入同一
// 线程，且 qsort 是同步调用，槽的生命期覆盖整个排序过程。
thread_local DirentCompare g_pending_compar = nullptr;

int dirent_compare_thunk(const void *left, const void *right) {
    // qsort 传进来的是**指向数组元素的指针**，数组元素类型是 struct dirent *，
    // 因此这里要还原成 const struct dirent **，与 bionic 的 scandir 契约一致。
    auto left_entry = static_cast<const struct dirent **>(const_cast<void *>(left));
    auto right_entry = static_cast<const struct dirent **>(const_cast<void *>(right));
    return g_pending_compar(*left_entry, *right_entry);
}

// 无 trampoline 时的 scandir 降级实现。
//
// 只依赖裸 syscall 与 fdopendir/readdir：opendir 自身被 hook，这里不能调用它，
// 否则会重入。
int scandir_at(int dirfd, const char *pathname, struct dirent ***name_list,
               DirentFilter filter, DirentCompare compar) {
    if (name_list == nullptr) {
        errno = EINVAL;
        return -1;
    }
    // 失败时调用方不应该看到一个未初始化的指针（bionic 在这里不保证，但我们
    // 的失败路径全是返回 -1，先清成 NULL 让“scandir 失败但 name_list 仍被读”
    // 变成可控的空指针判断而不是野指针）。
    *name_list = nullptr;

    const int fd = sys_openat(dirfd, pathname, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    DIR *dir = fdopendir(fd);
    if (dir == nullptr) {
        close(fd);
        return -1;
    }

    struct dirent **entries = nullptr;
    size_t count = 0;
    size_t capacity = 0;
    int result = 0;

    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (entry == nullptr) {
            if (errno != 0) {
                result = -1;
            }
            break;
        }
        if (filter != nullptr && filter(entry) == 0) {
            continue;
        }
        if (count == capacity) {
            const size_t grown = capacity == 0 ? 32 : capacity * 2;
            auto **resized = static_cast<struct dirent **>(
                    realloc(entries, grown * sizeof(*entries)));
            if (resized == nullptr) {
                result = -1;
                errno = ENOMEM;
                break;
            }
            entries = resized;
            capacity = grown;
        }
        // readdir 的缓冲区会被下一次调用覆盖，必须按 d_reclen 复制。
        const size_t length = (entry->d_reclen + 3) & ~static_cast<size_t>(3);
        auto *copy = static_cast<struct dirent *>(malloc(length));
        if (copy == nullptr) {
            result = -1;
            errno = ENOMEM;
            break;
        }
        memcpy(copy, entry, entry->d_reclen);
        entries[count++] = copy;
    }

    // closedir 会 close(fd)，失败时可能覆盖 errno；先存下来再还回去，
    // 否则调用方拿到的错误码是 close 的而不是 readdir/malloc 的。
    const int saved_errno = result != 0 ? errno : 0;
    closedir(dir);

    if (result != 0) {
        for (size_t i = 0; i < count; ++i) {
            free(entries[i]);
        }
        free(entries);
        errno = saved_errno != 0 ? saved_errno : EIO;
        return -1;
    }

    if (compar != nullptr && count > 1) {
        // 排序失败没有意义，但必须保证异常/崩溃不留下脏的线程局部槽。
        g_pending_compar = compar;
        qsort(entries, count, sizeof(*entries), dirent_compare_thunk);
        g_pending_compar = nullptr;
    }
    *name_list = entries;
    return static_cast<int>(count);
}

}  // namespace

DIR *hooked_opendir(const char *pathname) {
    // opendir/scandir 也可能出现在 posix_spawn 的文件动作里，一律走零分配版本。
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_opendir.get()) {
        return original(final_path);
    }

    const int fd = sys_open(final_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return nullptr;
    }
    DIR *dir = fdopendir(fd);
    if (dir == nullptr) {
        close(fd);
    }
    return dir;
}

int hooked_scandir(const char *pathname, struct dirent ***name_list,
                   DirentFilter filter, DirentCompare compar) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_scandir.get()) {
        return original(final_path, name_list, filter, compar);
    }
    return scandir_at(AT_FDCWD, final_path, name_list, filter, compar);
}

int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                     DirentFilter filter, DirentCompare compar) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    if (auto original = g_scandirat.get()) {
        return original(at.dirfd, at.path(), name_list, filter, compar);
    }
    return scandir_at(at.dirfd, at.path(), name_list, filter, compar);
}

}  // namespace box::io
