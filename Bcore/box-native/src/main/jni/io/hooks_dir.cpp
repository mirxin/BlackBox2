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

// 无 trampoline 时的 scandir 降级实现。
//
// 只依赖裸 syscall 与 fdopendir/readdir：opendir 自身被 hook，这里不能调用它，
// 否则会重入。
int scandir_at(int dirfd, const char *pathname, struct dirent ***name_list,
               DirentFilter filter, DirentCompare compar) {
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

    closedir(dir);

    if (result != 0) {
        for (size_t i = 0; i < count; ++i) {
            free(entries[i]);
        }
        free(entries);
        return -1;
    }

    if (compar != nullptr && count > 1) {
        qsort(entries, count, sizeof(*entries),
              reinterpret_cast<int (*)(const void *, const void *)>(compar));
    }
    *name_list = entries;
    return static_cast<int>(count);
}

}  // namespace

DIR *hooked_opendir(const char *pathname) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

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
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_scandir.get()) {
        return original(final_path, name_list, filter, compar);
    }
    return scandir_at(AT_FDCWD, final_path, name_list, filter, compar);
}

int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                     DirentFilter filter, DirentCompare compar) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_scandirat.get()) {
        return original(at.dirfd, at.path(), name_list, filter, compar);
    }
    return scandir_at(at.dirfd, at.path(), name_list, filter, compar);
}

}  // namespace box::io
