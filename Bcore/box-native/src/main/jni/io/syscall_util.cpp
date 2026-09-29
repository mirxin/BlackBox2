#include "syscall_util.h"

#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace box::io {

int sys_open(const char *pathname, int flags, mode_t mode) {
    return static_cast<int>(syscall(SYS_openat, AT_FDCWD, pathname, flags, mode));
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
    const int ret = sys_unlink(pathname);
    if (ret == 0) {
        return 0;
    }
    return static_cast<int>(syscall(SYS_unlinkat, AT_FDCWD, pathname, AT_REMOVEDIR));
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

}  // namespace box::io
