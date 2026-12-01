#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "io/io.h"

namespace box {
namespace {

bool valid_mode(const char *mode) {
    if (mode != nullptr && mode[0] != '\0') {
        return true;
    }
    errno = EINVAL;
    return false;
}

// 无 trampoline 时用裸 syscall 复现：调用方几乎不检查 FILE* 是否可用。
FILE *reopen_without_trampoline(const char *pathname, const char *mode, FILE *stream) {
    const int fd = sys_open(pathname, Io::open_flags_from_fopen_mode(mode), 0666);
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

// 常在 vfork 子进程里出现：零分配、零加锁。
int Io::hooked_open(const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    const char *path = filter_open_path(apply_redirect_buf(pathname), flags);

    OpenFunc original = reinterpret_cast<OpenFunc>(Hook::slot_get2(g_open, g_open64));
    if (original != nullptr) {
        return original(path, flags, mode);
    }
    return sys_open(path, flags, mode);
}

int Io::hooked_openat(int dirfd, const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *path = filter_open_path(at.path(), flags);

    OpenAtFunc original = reinterpret_cast<OpenAtFunc>(Hook::slot_get2(g_openat, g_openat64));
    if (original != nullptr) {
        return original(at.dirfd, path, flags, mode);
    }
    return sys_openat(at.dirfd, path, flags, mode);
}

// FORTIFY 两参版：不 hook 会被 <bits/fortify/fcntl.h> 绕过重定向。
int Io::hooked_open_fortify(const char *pathname, int flags) {
    const char *path = filter_open_path(apply_redirect_buf(pathname), flags);

    OpenFortifyFunc original = reinterpret_cast<OpenFortifyFunc>(Hook::slot_get(g_open_fortify));
    if (original != nullptr) {
        return original(path, flags);
    }
    return sys_open(path, flags, 0);
}

int Io::hooked_openat_fortify(int dirfd, const char *pathname, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *path = filter_open_path(at.path(), flags);

    OpenAtFortifyFunc original =
            reinterpret_cast<OpenAtFortifyFunc>(Hook::slot_get(g_openat_fortify));
    if (original != nullptr) {
        return original(at.dirfd, path, flags);
    }
    return sys_openat(at.dirfd, path, flags, 0);
}

FILE *Io::hooked_fopen(const char *pathname, const char *mode) {
    if (!valid_mode(mode)) {
        return nullptr;
    }
    const int flags = open_flags_from_fopen_mode(mode);
    const char *path = filter_open_path(apply_redirect_buf(pathname), flags);

    FopenFunc original = reinterpret_cast<FopenFunc>(Hook::slot_get2(g_fopen, g_fopen64));
    if (original != nullptr) {
        return original(path, mode);
    }

    const int fd = sys_open(path, flags, 0666);
    if (fd < 0) {
        return nullptr;
    }
    FILE *file = fdopen(fd, mode);
    if (file == nullptr) {
        sys_close(fd);
    }
    return file;
}

FILE *Io::hooked_freopen(const char *pathname, const char *mode, FILE *stream) {
    if (!valid_mode(mode)) {
        return nullptr;
    }
    FreopenFunc original = reinterpret_cast<FreopenFunc>(Hook::slot_get2(g_freopen, g_freopen64));
    if (pathname == nullptr) {
        if (original != nullptr) {
            return original(nullptr, mode, stream);
        }
        errno = ENOSYS;
        return nullptr;
    }

    const int flags = open_flags_from_fopen_mode(mode);
    const char *path = filter_open_path(apply_redirect_buf(pathname), flags);
    if (original != nullptr) {
        return original(path, mode, stream);
    }
    return reopen_without_trampoline(path, mode, stream);
}

int Io::hooked_creat(const char *pathname, mode_t mode) {
    const int flags = O_CREAT | O_WRONLY | O_TRUNC;
    const char *path = filter_open_path(apply_redirect_buf(pathname), flags);

    CreatFunc original = reinterpret_cast<CreatFunc>(Hook::slot_get2(g_creat, g_creat64));
    if (original != nullptr) {
        return original(path, mode);
    }
    return sys_open(path, flags, mode);
}

}  // namespace box
