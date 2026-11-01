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

// 超长时明确置空串，避免调用方读到未初始化缓冲。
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

// 相对路径解析用的两块 PATH_MAX 缓冲：放线程局部而不是栈上，
// 因为所有 io hook 都会间接走到这里，而 hook 线程栈可能很小。
struct ResolveScratch {
    char base[PATH_MAX];
    char real[PATH_MAX];
};

thread_local ResolveScratch g_resolve_scratch;

// 把 cwd 或 /proc/self/fd 的目标还原成 guest 视角的逻辑路径。
bool reverse_base_into(const char *raw, char *out, size_t out_size) {
    if (reverse_redirect_into(raw, out, out_size)) {
        return true;
    }
    copy_string(out, out_size, raw);
    if (out[0] == '\0') {
        errno = ENAMETOOLONG;
        return false;
    }
    return true;
}

}  // namespace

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
        // 已删除的文件不能再作为相对路径基准。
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
    thread_local char buffer[PATH_MAX];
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

// 无 trampoline 时的 realpath：拼绝对路径并归一化，不解析符号链接、不校验存在性。
char *fallback_realpath(const char *path, char *resolved) {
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
        const size_t base_length = strlen(g_resolve_scratch.base);
        const size_t path_length = strlen(path);
        const bool at_root = base_length == 1 && g_resolve_scratch.base[0] == '/';
        if (base_length + (at_root ? 0 : 1) + path_length >= sizeof(absolute)) {
            errno = ENAMETOOLONG;
            return nullptr;
        }
        memcpy(absolute, g_resolve_scratch.base, base_length);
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

}  // namespace box::io
