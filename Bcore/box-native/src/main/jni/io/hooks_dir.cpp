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

// 老 NDK 的 sys/syscall.h 里不一定有 SYS_getdents64（arm64 上它一直是 61）。
#ifndef SYS_getdents64
#ifdef __NR_getdents64
#define SYS_getdents64 __NR_getdents64
#else
#define SYS_getdents64 61
#endif
#endif

// 目录枚举：opendir/scandir 的路径映射到虚拟目录，使 readdir 得到的目录项与
// 后续 open/stat 的重定向视图一致。
namespace box::io {
namespace {

using DirentFilter = int (*)(const struct dirent *);
using DirentCompare = int (*)(const struct dirent **, const struct dirent **);

}  // namespace

// getdents64 是 readdir 的实际后端，也是“目录里能看到哪些条目”的最后一道关口。
// 记录解析与原地压缩都在 view_filter.cpp（raw svc 层的 gate 也要用同一套布局）。
//
// 压缩之后可能一条都不剩（某一批恰好全是镜像容器文件），那不是 EOF：内核在返回
// 之前已经推进了目录偏移，再发一次就能拿到后面的条目。直接返回 0 会让调用方以为
// 目录到此为止，应用自己看到的目录就少了一截——这属于副作用外泄，比不隐藏更容易
// 被察觉（多了几个文件无害，少了应用自己的文件是 bug）。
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
    // 补读次数用尽：当成 EOF 收工，绝不无限循环。真实目录里不可能连续这么多批
    // 全是镜像文件，走到这里说明遇到的是异常输入（比如 fd 不可继续读）。
    return 0;
}

namespace {

// qsort 回调无法直接转发到 scandir 的 compar（签名不同，强转是未定义行为）。
// 把 compar 放进线程局部槽，由转发函数取出条目指针再调用。
thread_local DirentCompare g_pending_compar = nullptr;

int dirent_compare_thunk(const void *left, const void *right) {
    // qsort 传入的是"指向数组元素"的指针，元素类型是 struct dirent*。
    // 先解引用取出条目指针，再用局部变量的地址调用 compar。
    const struct dirent *left_entry =
            *static_cast<struct dirent *const *>(const_cast<void *>(left));
    const struct dirent *right_entry =
            *static_cast<struct dirent *const *>(const_cast<void *>(right));
    return g_pending_compar(&left_entry, &right_entry);
}

// 无 trampoline 时的 scandir：只用裸 syscall + fdopendir/readdir，
// 不能调 opendir（它自己已被 hook，会重入）。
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

    // closedir 会覆盖 errno，先存下真正的错误码。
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

// opendir 也会出现在 posix_spawn 的文件动作里，走零分配版本。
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
