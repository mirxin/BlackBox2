#include "path_util.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "io_util.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {
namespace {

void copy_string(char *out, size_t capacity, const char *value) {
    const size_t length = strlen(value);
    if (length >= capacity) {
        return;
    }
    memcpy(out, value, length + 1);
}

}  // namespace

std::string normalize_path(const std::string &raw) {
    if (raw.empty() || raw.size() >= PATH_MAX) {
        return raw;
    }
    char buffer[PATH_MAX];
    memcpy(buffer, raw.c_str(), raw.size() + 1);
    normalize_path_in_place(buffer);
    return std::string(buffer);
}

bool resolve_at_path_into(int dirfd, const char *pathname, char *out,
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

    char base[PATH_MAX];
    char real[PATH_MAX];
    if (dirfd == AT_FDCWD) {
        if (sys_getcwd(real, sizeof(real)) == nullptr) {
            return false;
        }
    } else {
        char proc[64];
        snprintf(proc, sizeof(proc), "/proc/self/fd/%d", dirfd);
        const ssize_t length = sys_readlink(proc, real, sizeof(real) - 1);
        if (length <= 0) {
            return false;
        }
        real[length] = '\0';
        constexpr const char kDeletedSuffix[] = " (deleted)";
        const size_t real_length = static_cast<size_t>(length);
        const size_t suffix_length = sizeof(kDeletedSuffix) - 1;
        if (real_length > suffix_length &&
            strcmp(real + real_length - suffix_length, kDeletedSuffix) == 0) {
            errno = ENOENT;
            return false;
        }
    }

    // 真实 cwd / fd 目标若位于虚拟根下，换回 guest 看到的逻辑路径。
    if (!reverse_redirect_into(real, base, sizeof(base))) {
        copy_string(base, sizeof(base), real);
    }

    const size_t base_length = strlen(base);
    const bool at_root = base_length == 1 && base[0] == '/';
    if (base_length + (at_root ? 0 : 1) + path_length >= out_size) {
        errno = ENAMETOOLONG;
        return false;
    }
    memcpy(out, base, base_length);
    size_t offset = base_length;
    if (!at_root) {
        out[offset++] = '/';
    }
    memcpy(out + offset, pathname, path_length + 1);
    return true;
}

std::string resolve_at_path(int dirfd, const char *pathname) {
    char buffer[PATH_MAX];
    if (!resolve_at_path_into(dirfd, pathname, buffer, sizeof(buffer))) {
        return std::string();
    }
    return std::string(buffer);
}

int open_flags_from_fopen_mode(const char *mode) {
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

char *fallback_realpath(const char *path, char *resolved) {
    if (path == nullptr) {
        errno = EINVAL;
        return nullptr;
    }

    char absolute[PATH_MAX];
    if (path[0] == '/') {
        if (strlen(path) >= sizeof(absolute)) {
            errno = ENAMETOOLONG;
            return nullptr;
        }
        copy_string(absolute, sizeof(absolute), path);
    } else {
        char real[PATH_MAX];
        char base[PATH_MAX];
        if (sys_getcwd(real, sizeof(real)) == nullptr) {
            return nullptr;
        }
        if (!reverse_redirect_into(real, base, sizeof(base))) {
            copy_string(base, sizeof(base), real);
        }
        const size_t base_length = strlen(base);
        const size_t path_length = strlen(path);
        const bool at_root = base_length == 1 && base[0] == '/';
        if (base_length + (at_root ? 0 : 1) + path_length >= sizeof(absolute)) {
            errno = ENAMETOOLONG;
            return nullptr;
        }
        memcpy(absolute, base, base_length);
        size_t offset = base_length;
        if (!at_root) {
            absolute[offset++] = '/';
        }
        memcpy(absolute + offset, path, path_length + 1);
    }

    normalize_path_in_place(absolute);
    if (absolute[0] == '\0') {
        errno = ENOENT;
        return nullptr;
    }
    if (strlen(absolute) >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return nullptr;
    }
    if (resolved != nullptr) {
        return strcpy(resolved, absolute);
    }
    return strdup(absolute);
}

}  // namespace box::io
