#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "open_filter.h"
#include "path_util.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {
namespace {

// fopen 的 mode 合法性检查，空/空串返回 false。
bool valid_mode(const char *mode) {
    if (mode != nullptr && mode[0] != '\0') {
        return true;
    }
    errno = EINVAL;
    return false;
}

// 没有 freopen trampoline 时用裸 syscall 复现：冲刷旧流后把它的 fd 换成新文件。
// 调用方几乎从不检查 freopen 返回值，必须返回可用的 FILE* 而不是 nullptr。
FILE *reopen_without_trampoline(const char *pathname, const char *mode, FILE *stream) {
    const int fd = sys_open(pathname, open_flags_from_fopen_mode(mode), 0666);
    if (fd < 0) {
        return nullptr;
    }
    if (stream == nullptr) {
        FILE *file = fdopen(fd, mode);
        if (file == nullptr) {
            sys_close(fd);
        }
        return file;
    }

    fflush(stream);
    const int target = fileno(stream);
    if (target < 0) {
        sys_close(fd);
        errno = EBADF;
        return nullptr;
    }
    if (target != fd) {
        if (dup2(fd, target) < 0) {
            const int error = errno;
            sys_close(fd);
            errno = error;
            return nullptr;
        }
        sys_close(fd);
    }
    clearerr(stream);
    return stream;
}

}  // namespace

// open 家族在 posix_spawn 的 vfork 子进程里高频出现，那里不能分配内存也不能取锁，
// 因此一律走零分配的 *_buf / *_into 版本。
int hooked_open(const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    const char *final_path = filter_open_path(apply_redirect_buf(pathname), flags);
    return dispatch(pick_original(g_open, g_open64), sys_open, final_path, flags, mode);
}

int hooked_openat(int dirfd, const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *final_path = filter_open_path(at.path(), flags);
    return dispatch(pick_original(g_openat, g_openat64), sys_openat, at.dirfd, final_path, flags, mode);
}

// FORTIFY 两参版本：<bits/fortify/fcntl.h> 会改写调用目标，不 hook 会绕过重定向。
int hooked_open_fortify(const char *pathname, int flags) {
    const char *final_path = filter_open_path(apply_redirect_buf(pathname), flags);
    if (auto original = pick_original(g_open_fortify)) {
        return original(final_path, flags);
    }
    return sys_open(final_path, flags, 0);
}

int hooked_openat_fortify(int dirfd, const char *pathname, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *final_path = filter_open_path(at.path(), flags);
    if (auto original = pick_original(g_openat_fortify)) {
        return original(at.dirfd, final_path, flags);
    }
    return sys_openat(at.dirfd, final_path, flags, 0);
}

FILE *hooked_fopen(const char *pathname, const char *mode) {
    if (!valid_mode(mode)) {
        return nullptr;
    }
    const int flags = open_flags_from_fopen_mode(mode);
    const char *final_path = filter_open_path(apply_redirect_buf(pathname), flags);

    if (auto original = pick_original(g_fopen, g_fopen64)) {
        return original(final_path, mode);
    }

    const int fd = sys_open(final_path, flags, 0666);
    if (fd < 0) {
        return nullptr;
    }
    FILE *file = fdopen(fd, mode);
    if (file == nullptr) {
        sys_close(fd);
    }
    return file;
}

FILE *hooked_freopen(const char *pathname, const char *mode, FILE *stream) {
    if (!valid_mode(mode)) {
        return nullptr;
    }
    // pathname 为 nullptr 表示只改 stream 的模式，不涉及路径映射。
    if (pathname == nullptr) {
        if (auto original = pick_original(g_freopen, g_freopen64)) {
            return original(nullptr, mode, stream);
        }
        errno = ENOSYS;
        return nullptr;
    }

    const int flags = open_flags_from_fopen_mode(mode);
    const char *final_path = filter_open_path(apply_redirect_buf(pathname), flags);

    if (auto original = pick_original(g_freopen, g_freopen64)) {
        return original(final_path, mode, stream);
    }
    return reopen_without_trampoline(final_path, mode, stream);
}

int hooked_creat(const char *pathname, mode_t mode) {
    const int flags = O_CREAT | O_WRONLY | O_TRUNC;
    const char *final_path = filter_open_path(apply_redirect_buf(pathname), flags);
    if (auto original = pick_original(g_creat, g_creat64)) {
        return original(final_path, mode);
    }
    return sys_open(final_path, flags, mode);
}

}  // namespace box::io
