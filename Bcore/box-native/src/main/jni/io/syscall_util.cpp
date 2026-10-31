#include "syscall_util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace box::io {

int sys_open(const char *pathname, int flags, mode_t mode) {
    return static_cast<int>(syscall(SYS_openat, AT_FDCWD, pathname, flags, mode));
}

int sys_close(int fd) {
    return static_cast<int>(syscall(SYS_close, fd));
}

ssize_t sys_read(int fd, void *buf, size_t count) {
    return syscall(SYS_read, fd, buf, count);
}

int sys_openat(int dirfd, const char *pathname, int flags, mode_t mode) {
    return static_cast<int>(syscall(SYS_openat, dirfd, pathname, flags, mode));
}

int sys_access(const char *pathname, int mode) {
    return static_cast<int>(syscall(SYS_faccessat, AT_FDCWD, pathname, mode, 0));
}

int sys_faccessat(int dirfd, const char *pathname, int mode, int flags) {
    return static_cast<int>(syscall(SYS_faccessat, dirfd, pathname, mode, flags));
}

int sys_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags) {
    return static_cast<int>(syscall(SYS_newfstatat, dirfd, pathname, buf, flags));
}

ssize_t sys_readlink(const char *pathname, char *buf, size_t bufsiz) {
    return syscall(SYS_readlinkat, AT_FDCWD, pathname, buf, bufsiz);
}

ssize_t sys_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    return syscall(SYS_readlinkat, dirfd, pathname, buf, bufsiz);
}

int sys_unlink(const char *pathname) {
    return static_cast<int>(syscall(SYS_unlinkat, AT_FDCWD, pathname, 0));
}

int sys_unlinkat(int dirfd, const char *pathname, int flags) {
    return static_cast<int>(syscall(SYS_unlinkat, dirfd, pathname, flags));
}

int sys_remove(const char *pathname) {
    if (sys_unlink(pathname) == 0) {
        return 0;
    }
    // 与 bionic 一致：只有 unlink 报 EISDIR 时才按目录重试，
    // 否则会把 EACCES/ENOENT 等错误错误地覆盖成 ENOTDIR。
    if (errno != EISDIR) {
        return -1;
    }
    return sys_rmdir(pathname);
}

int sys_rename(const char *oldpath, const char *newpath) {
    return static_cast<int>(
        syscall(SYS_renameat, AT_FDCWD, oldpath, AT_FDCWD, newpath));
}

int sys_renameat(int olddirfd, const char *oldpath, int newdirfd,
                 const char *newpath) {
    return static_cast<int>(syscall(SYS_renameat, olddirfd, oldpath, newdirfd, newpath));
}

int sys_mkdir(const char *pathname, mode_t mode) {
    return static_cast<int>(syscall(SYS_mkdirat, AT_FDCWD, pathname, mode));
}

int sys_mkdirat(int dirfd, const char *pathname, mode_t mode) {
    return static_cast<int>(syscall(SYS_mkdirat, dirfd, pathname, mode));
}

int sys_rmdir(const char *pathname) {
    return static_cast<int>(syscall(SYS_unlinkat, AT_FDCWD, pathname, AT_REMOVEDIR));
}

int sys_chmod(const char *pathname, mode_t mode) {
    return static_cast<int>(syscall(SYS_fchmodat, AT_FDCWD, pathname, mode, 0));
}

int sys_fchmod(int fd, mode_t mode) {
    return static_cast<int>(syscall(SYS_fchmod, fd, mode));
}

int sys_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    return static_cast<int>(syscall(SYS_fchmodat, dirfd, pathname, mode, flags));
}

int sys_chdir(const char *pathname) {
    return static_cast<int>(syscall(SYS_chdir, pathname));
}

char *sys_getcwd(char *buf, size_t size) {
    if (buf == nullptr) {
        // 对齐 bionic：size 为 0 时按 PATH_MAX 分配。
        if (size == 0) {
            size = 4096;
        }
        char *allocated = static_cast<char *>(malloc(size));
        if (allocated == nullptr) {
            errno = ENOMEM;
            return nullptr;
        }
        const long ret = syscall(SYS_getcwd, allocated, size);
        if (ret < 0) {
            free(allocated);
            return nullptr;
        }
        return allocated;
    }

    const long ret = syscall(SYS_getcwd, buf, size);
    if (ret < 0) {
        return nullptr;
    }
    return buf;
}

int sys_execve(const char *pathname, char *const argv[], char *const envp[]) {
    return static_cast<int>(syscall(SYS_execve, pathname, argv, envp));
}

}  // namespace box::io
