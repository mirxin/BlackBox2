#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>

#include "common/syscall_util.h"
#include "io/io.h"

#ifndef SYS_getdents64
#ifdef __NR_getdents64
#define SYS_getdents64 __NR_getdents64
#else
#define SYS_getdents64 61
#endif
#endif

namespace box {
namespace {

using DirentFilter = int (*)(const struct dirent *);
using DirentCompare = int (*)(const struct dirent **, const struct dirent **);

// qsort 回调与 compar 签名不同，强转是 UB：compar 放线程局部，由转发函数取条目指针。
thread_local DirentCompare g_pending_compar = nullptr;

int dirent_compare_thunk(const void *left, const void *right) {
    const struct dirent *left_entry =
            *static_cast<struct dirent *const *>(const_cast<void *>(left));
    const struct dirent *right_entry =
            *static_cast<struct dirent *const *>(const_cast<void *>(right));
    return g_pending_compar(&left_entry, &right_entry);
}

// 无 trampoline：裸 syscall + fdopendir/readdir，不能调已 hook 的 opendir。
int scandir_at(int dirfd, const char *pathname, struct dirent ***name_list,
               DirentFilter filter, DirentCompare compar) {
    if (name_list == nullptr) {
        errno = EINVAL;
        return -1;
    }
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
            struct dirent **resized = static_cast<struct dirent **>(
                    realloc(entries, grown * sizeof(*entries)));
            if (resized == nullptr) {
                result = -1;
                errno = ENOMEM;
                break;
            }
            entries = resized;
            capacity = grown;
        }
        // readdir 缓冲会被下次调用覆盖，必须复制。
        const size_t length = (entry->d_reclen + 3) & ~static_cast<size_t>(3);
        struct dirent *copy = static_cast<struct dirent *>(malloc(length));
        if (copy == nullptr) {
            result = -1;
            errno = ENOMEM;
            break;
        }
        memcpy(copy, entry, entry->d_reclen);
        entries[count++] = copy;
    }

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

// 一批全被隐藏不是 EOF（内核已推进目录偏移）；补读用尽才当 EOF，否则调用方会提前结束枚举。
ssize_t Io::hooked_getdents64(int fd, void *dirp, size_t count) {
    Getdents64Func original = reinterpret_cast<Getdents64Func>(Hook::slot_get(g_getdents64));

    for (int attempt = 0; attempt <= kDirentFilterRetries; ++attempt) {
        const ssize_t result =
                original != nullptr
                        ? original(fd, dirp, count)
                        : static_cast<ssize_t>(syscall(SYS_getdents64, fd, dirp, count));
        if (result <= 0) {
            return result;
        }
        const size_t kept = filter_dirent_buffer(dirp, static_cast<size_t>(result));
        if (kept != 0) {
            return static_cast<ssize_t>(kept);
        }
    }
    return 0;
}

// 也出现在 posix_spawn 的文件动作里：零分配。
DIR *Io::hooked_opendir(const char *pathname) {
    const char *path = apply_redirect_buf(pathname);

    OpendirFunc original = reinterpret_cast<OpendirFunc>(Hook::slot_get(g_opendir));
    if (original != nullptr) {
        return original(path);
    }

    const int fd = sys_open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return nullptr;
    }
    DIR *dir = fdopendir(fd);
    if (dir == nullptr) {
        sys_close(fd);
    }
    return dir;
}

int Io::hooked_scandir(const char *pathname, struct dirent ***name_list,
                       DirentFilter filter, DirentCompare compar) {
    const char *path = apply_redirect_buf(pathname);

    ScandirFunc original = reinterpret_cast<ScandirFunc>(Hook::slot_get2(g_scandir, g_scandir64));
    if (original != nullptr) {
        return original(path, name_list, filter, compar);
    }
    return scandir_at(AT_FDCWD, path, name_list, filter, compar);
}

int Io::hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                         DirentFilter filter, DirentCompare compar) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    ScandiratFunc original =
            reinterpret_cast<ScandiratFunc>(Hook::slot_get2(g_scandirat, g_scandirat64));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), name_list, filter, compar);
    }
    return scandir_at(at.dirfd, at.path(), name_list, filter, compar);
}

}  // namespace box
