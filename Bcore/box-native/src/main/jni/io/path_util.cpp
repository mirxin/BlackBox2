#include "io/io.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "common/util.h"

namespace box {
namespace {

void copy_string(char *out, size_t capacity, const char *value) {
    if (out == nullptr || capacity == 0) {
        return;
    }
    const size_t length = value == nullptr ? 0 : strlen(value);
    if (length >= capacity) {
        out[0] = '\0';
        return;
    }
    memcpy(out, value, length + 1);
}

// 线程局部：所有 io hook 都间接走到这里，而 hook 线程栈可能很小。
struct ResolveScratch {
    char base[PATH_MAX];
    char real[PATH_MAX];
};

thread_local ResolveScratch g_resolve_scratch;

bool reverse_base_into(const char *raw, char *out, size_t out_size) {
    if (Io::reverse_redirect_into(raw, out, out_size)) {
        return true;
    }
    copy_string(out, out_size, raw);
    if (out[0] == '\0') {
        errno = ENAMETOOLONG;
        return false;
    }
    return true;
}

// 拼接 base + '/' + relative，base 为 "/" 时不重复加斜杠。
bool join_path(const char *base, const char *relative, char *out, size_t out_size) {
    const size_t base_length = strlen(base);
    const size_t relative_length = strlen(relative);
    const bool at_root = base_length == 1 && base[0] == '/';
    if (base_length + (at_root ? 0 : 1) + relative_length >= out_size) {
        errno = ENAMETOOLONG;
        return false;
    }
    memcpy(out, base, base_length);
    size_t offset = base_length;
    if (!at_root) {
        out[offset++] = '/';
    }
    memcpy(out + offset, relative, relative_length + 1);
    return true;
}

}  // namespace

bool Io::resolve_at_path_into(int dirfd, const char *pathname, char *out,
                              size_t out_size) {
    if (pathname == nullptr || out == nullptr || out_size == 0) {
        errno = EINVAL;
        return false;
    }
    const size_t path_length = strlen(pathname);
    if (path_length == 0) {
        errno = ENOENT;
        return false;
    }
    if (pathname[0] == '/') {
        if (path_length >= out_size) {
            errno = ENAMETOOLONG;
            return false;
        }
        memcpy(out, pathname, path_length + 1);
        return true;
    }

    char *base = g_resolve_scratch.base;
    char *real = g_resolve_scratch.real;
    if (dirfd == AT_FDCWD) {
        if (sys_getcwd(real, PATH_MAX) == nullptr) {
            return false;
        }
    } else {
        char proc[64];
        snprintf(proc, sizeof(proc), "/proc/self/fd/%d", dirfd);
        const ssize_t length = sys_readlink(proc, real, PATH_MAX - 1);
        if (length <= 0 || static_cast<size_t>(length) >= PATH_MAX) {
            return false;
        }
        real[length] = '\0';
        constexpr char kDeletedSuffix[] = " (deleted)";
        const size_t suffix_length = sizeof(kDeletedSuffix) - 1;
        const size_t real_length = static_cast<size_t>(length);
        if (real_length > suffix_length &&
            strcmp(real + real_length - suffix_length, kDeletedSuffix) == 0) {
            errno = ENOENT;
            return false;
        }
    }

    if (!reverse_base_into(real, base, PATH_MAX)) {
        return false;
    }
    return join_path(base, pathname, out, out_size);
}

int Io::open_flags_from_fopen_mode(const char *mode) {
    if (mode == nullptr || mode[0] == '\0') {
        return O_RDONLY;
    }
    const bool plus = strchr(mode, '+') != nullptr;
    int flags = 0;
    switch (mode[0]) {
        case 'r':
            flags = plus ? O_RDWR : O_RDONLY;
            break;
        case 'w':
            flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_TRUNC;
            break;
        case 'a':
            flags = (plus ? O_RDWR : O_WRONLY) | O_CREAT | O_APPEND;
            break;
        default:
            return O_RDONLY;
    }
    for (const char *cursor = mode + 1; *cursor != '\0'; ++cursor) {
        if (*cursor == 'e') {
            flags |= O_CLOEXEC;
        } else if (*cursor == 'x') {
            flags |= O_EXCL;
        }
    }
    return flags;
}

char *Io::fallback_realpath(const char *path, char *resolved) {
    if (path == nullptr) {
        errno = EINVAL;
        return nullptr;
    }

    thread_local char absolute[PATH_MAX];
    if (path[0] == '/') {
        if (strlen(path) >= sizeof(absolute)) {
            errno = ENAMETOOLONG;
            return nullptr;
        }
        copy_string(absolute, sizeof(absolute), path);
    } else {
        if (sys_getcwd(g_resolve_scratch.real, PATH_MAX) == nullptr) {
            return nullptr;
        }
        if (!reverse_base_into(g_resolve_scratch.real, g_resolve_scratch.base,
                               PATH_MAX)) {
            return nullptr;
        }
        if (!join_path(g_resolve_scratch.base, path, absolute, sizeof(absolute))) {
            return nullptr;
        }
    }

    Util::normalize_path_in_place(absolute);
    if (absolute[0] == '\0') {
        errno = ENOENT;
        return nullptr;
    }
    const size_t length = strlen(absolute);
    if (length >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return nullptr;
    }
    if (resolved != nullptr) {
        memcpy(resolved, absolute, length + 1);
        return resolved;
    }
    return strdup(absolute);
}

}  // namespace box
