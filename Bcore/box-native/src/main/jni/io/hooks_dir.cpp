#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"
#include "view_filter.h"

// 老 NDK 头里不一定有 SYS_getdents64（arm64 一直是 61）。
#ifndef SYS_getdents64
#ifdef __NR_getdents64
#define SYS_getdents64 __NR_getdents64
#else
#define SYS_getdents64 61
#endif
#endif

namespace box::io {
namespace {

using DirentFilter = int (*)(const struct dirent *);
using DirentCompare = int (*)(const struct dirent **, const struct dirent **);

}  // namespace

// 压缩后可能一条不剩（某一批全是镜像文件），那不是 EOF：内核返回前已推进目录偏移，
// 再发一次就有后面的条目，直接返回 0 会让调用方以为目录到此为止。
ssize_t hooked_getdents64(int fd, void *dirp, size_t count) {
    for (int attempt = 0; attempt <= kDirentFilterRetries; ++attempt) {
        ssize_t result;
        if (auto original = pick_original(g_getdents64)) {
            result = original(fd, dirp, count);
        } else {
            result = static_cast<ssize_t>(syscall(SYS_getdents64, fd, dirp, count));
        }
        if (result <= 0) {
            return result;
        }
        const size_t kept = filter_dirent_buffer(dirp, static_cast<size_t>(result));
        if (kept != 0) {
            return static_cast<ssize_t>(kept);
        }
    }
    // 补读用尽当成 EOF：真实目录不可能连续这么多批全是镜像文件。
    return 0;
}

namespace {

// qsort 回调与 scandir 的 compar 签名不同，强转是未定义行为。compar 放线程局部槽，
// 由转发函数取出条目指针再调。
thread_local DirentCompare g_pending_compar = nullptr;

int dirent_compare_thunk(const void *left, const void *right) {
    // qsort 传入「指向数组元素」的指针，元素类型是 struct dirent*。
    const struct dirent *left_entry =
            *static_cast<struct dirent *const *>(const_cast<void *>(left));
    const struct dirent *right_entry =
            *static_cast<struct dirent *const *>(const_cast<void *>(right));
    return g_pending_compar(&left_entry, &right_entry);
}

// 无 trampoline 时的 scandir：裸 syscall + fdopendir/readdir。不能调 opendir（已 hook，会重入）。
int scandir_at(int dirfd, const char *pathname, struct dirent ***name_list,
               DirentFilter filter, DirentCompare compar) {
    if (name_list == nullptr) {
        errno = EINVAL;
        return -1;
    }
    // 失败时调用方不应看到未初始化指针。
    *name_list = nullptr;

    const int fd = sys_openat(dirfd, pathname, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    DIR *dir = fdopendir(fd);
    if (dir == nullptr) {
        sys_close(fd);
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
        // readdir 的缓冲区会被下次调用覆盖，按 d_reclen 复制。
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

    // closedir 会覆盖 errno。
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
        g_pending_compar = compar;
        qsort(entries, count, sizeof(*entries), dirent_compare_thunk);
        g_pending_compar = nullptr;
    }
    *name_list = entries;
    return static_cast<int>(count);
}

}  // namespace

// opendir 也出现在 posix_spawn 的文件动作里，走零分配版本。
DIR *hooked_opendir(const char *pathname) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = pick_original(g_opendir)) {
        return original(final_path);
    }

    const int fd = sys_open(final_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return nullptr;
    }
    DIR *dir = fdopendir(fd);
    if (dir == nullptr) {
        sys_close(fd);
    }
    return dir;
}

int hooked_scandir(const char *pathname, struct dirent ***name_list,
                   DirentFilter filter, DirentCompare compar) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = pick_original(g_scandir, g_scandir64)) {
        return original(final_path, name_list, filter, compar);
    }
    return scandir_at(AT_FDCWD, final_path, name_list, filter, compar);
}

int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                     DirentFilter filter, DirentCompare compar) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    if (auto original = pick_original(g_scandirat, g_scandirat64)) {
        return original(at.dirfd, at.path(), name_list, filter, compar);
    }
    return scandir_at(at.dirfd, at.path(), name_list, filter, compar);
}

}  // namespace box::io
