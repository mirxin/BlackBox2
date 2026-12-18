#include "io/io.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "common/util.h"

static void copy_string(char *out, size_t capacity, const char *value) {
    if (out == NULL || capacity == 0) {
        return;
    }
    const size_t length = value == NULL ? 0 : strlen(value);
    if (length >= capacity) {
        out[0] = '\0';
        return;
    }
    memcpy(out, value, length + 1);
}

// 线程局部：所有 io hook 都间接走到这里，而 hook 线程栈可能很小。
typedef struct resolve_scratch {
    char base[PATH_MAX];
    char real[PATH_MAX];
} box_io_resolve_scratch_t;

// C: 旧的 thread_local ResolveScratch 换成 _Thread_local 静态对象。
static _Thread_local box_io_resolve_scratch_t g_resolve_scratch;

static bool reverse_base_into(const char *raw, char *out, size_t out_size) {
    if (box_io_reverse_redirect_into(raw, out, out_size)) {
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
static bool join_path(const char *base, const char *relative, char *out, size_t out_size) {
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

bool box_io_resolve_at_path_into(int dirfd, const char *pathname, char *out,
                                 size_t out_size) {
    if (pathname == NULL || out == NULL || out_size == 0) {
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
        if (sys_getcwd(real, PATH_MAX) == NULL) {
            return false;
        }
    } else {
        if (dirfd < 0) {
            errno = EBADF;
            return false;
        }
        // 不经 snprintf：这个函数会从 vfork 子进程里的 execve hook 走到，只做手工拼接。
        char proc[64];
        static const char g_fd_proc_prefix[] = "/proc/self/fd/";
        const size_t prefix_length = sizeof(g_fd_proc_prefix) - 1;
        memcpy(proc, g_fd_proc_prefix, prefix_length);
        box_util_format_decimal(dirfd, proc + prefix_length,
                                sizeof(proc) - prefix_length);
        const ssize_t length = sys_readlink(proc, real, PATH_MAX - 1);
        if (length <= 0 || (size_t)length >= PATH_MAX) {
            return false;
        }
        real[length] = '\0';
        static const char g_deleted_suffix[] = " (deleted)";
        const size_t suffix_length = sizeof(g_deleted_suffix) - 1;
        const size_t real_length = (size_t)length;
        if (real_length > suffix_length &&
            strcmp(real + real_length - suffix_length, g_deleted_suffix) == 0) {
            errno = ENOENT;
            return false;
        }
    }

    if (!reverse_base_into(real, base, PATH_MAX)) {
        return false;
    }
    return join_path(base, pathname, out, out_size);
}

// open/openat 的 mode 只在 O_CREAT / O_TMPFILE 时存在；按可变参数提升用 int 读取。
//
// C: 旧实现在 io_util.h 里是 inline 模板函数库的一行；io.h 现在把它导出成函数。
//    语义逐字保留：flags 不含那两个位时读 va_arg 会是未定义行为，所以必须先判断。
mode_t box_io_take_open_mode(int flags, va_list args) {
    if (flags & (O_CREAT | O_TMPFILE)) {
        return (mode_t)va_arg(args, int);
    }
    return 0;
}

int box_io_open_flags_from_fopen_mode(const char *mode) {
    if (mode == NULL || mode[0] == '\0') {
        return O_RDONLY;
    }
    const bool plus = strchr(mode, '+') != NULL;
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

char *box_io_fallback_realpath(const char *path, char *resolved) {
    if (path == NULL || path[0] == '\0') {
        errno = path == NULL ? EINVAL : ENOENT;
        return NULL;
    }

    // cwd 读进 real 后不再需要；拼绝对路径时直接复用它当输出缓冲，少一份
    // PATH_MAX 的静态 TLS（§5.5）。
    char *absolute = g_resolve_scratch.real;
    if (path[0] == '/') {
        if (strlen(path) >= PATH_MAX) {
            errno = ENAMETOOLONG;
            return NULL;
        }
        copy_string(absolute, PATH_MAX, path);
    } else {
        if (sys_getcwd(absolute, PATH_MAX) == NULL) {
            return NULL;
        }
        if (!reverse_base_into(absolute, g_resolve_scratch.base, PATH_MAX)) {
            return NULL;
        }
        if (!join_path(g_resolve_scratch.base, path, absolute, PATH_MAX)) {
            return NULL;
        }
    }

    box_util_normalize_path_in_place(absolute);
    if (absolute[0] == '\0') {
        errno = ENOENT;
        return NULL;
    }
    const size_t length = strlen(absolute);
    if (length >= PATH_MAX) {
        errno = ENAMETOOLONG;
        return NULL;
    }
    if (resolved != NULL) {
        memcpy(resolved, absolute, length + 1);
        return resolved;
    }
    return strdup(absolute);
}
