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

// 超长时明确置空串而不是“什么都不写”：调用方随后会把它当路径读，
// 留一个未初始化缓冲比读到空串糟得多。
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

// 相对路径解析用的两块 PATH_MAX 缓冲。
//
// 放在线程局部而不是栈上：这些函数被每一个 io hook 间接调用，而 hook 可能跑在
// 栈很小的线程里（Kotlin 协程 worker / Binder / vfork 子进程复用调用线程栈，
// 见 AGENTS_MEMORY §5.4）。函数体内只用裸 syscall 与纯字符串操作，不会重入到
// 自己，所以线程局部是安全的；省下的 8KB 栈就是实打实的余量。
struct ResolveScratch {
    char base[PATH_MAX];
    char real[PATH_MAX];
};

thread_local ResolveScratch g_resolve_scratch;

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
    constexpr size_t kBufferSize = PATH_MAX;
    if (dirfd == AT_FDCWD) {
        if (sys_getcwd(real, kBufferSize) == nullptr) {
            return false;
        }
    } else {
        char proc[64];
        snprintf(proc, sizeof(proc), "/proc/self/fd/%d", dirfd);
        const ssize_t length = sys_readlink(proc, real, kBufferSize - 1);
        if (length <= 0 || static_cast<size_t>(length) >= kBufferSize) {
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
    if (!reverse_redirect_into(real, base, kBufferSize)) {
        copy_string(base, kBufferSize, real);
        if (base[0] == '\0') {
            errno = ENAMETOOLONG;
            return false;
        }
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
        char *real = g_resolve_scratch.real;
        char *base = g_resolve_scratch.base;
        if (sys_getcwd(real, PATH_MAX) == nullptr) {
            return nullptr;
        }
        if (!reverse_redirect_into(real, base, PATH_MAX)) {
            copy_string(base, PATH_MAX, real);
            if (base[0] == '\0') {
                errno = ENAMETOOLONG;
                return nullptr;
            }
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
    const size_t length = strlen(absolute);
    if (length >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return nullptr;
    }
    if (resolved != nullptr) {
        // libc 契约：调用方给的缓冲至少 PATH_MAX。这里仍按已知长度显式拷贝，
        // 不用 strcpy，避免将来有人在上面再套一层更小的缓冲。
        memcpy(resolved, absolute, length + 1);
        return resolved;
    }
    return strdup(absolute);
}

}  // namespace box::io
