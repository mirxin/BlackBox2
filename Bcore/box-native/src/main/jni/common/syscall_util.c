/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "common/syscall_util.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <unistd.h>

#define SYSCALL_UTIL_STATFS_VALID_FLAG 0x0020u
#define SYSCALL_UTIL_MAX_GETCWD_ALLOCATION (1u << 20)

#ifndef SYS_faccessat2
#define SYS_faccessat2 439
#endif
#ifndef SYS_fchmodat2
#define SYS_fchmodat2 452
#endif

extern uint64_t android_fdsan_get_owner_tag(int fd) __attribute__((weak));
extern int android_fdsan_close_with_tag(int fd, uint64_t tag) __attribute__((weak));
extern void android_fdsan_exchange_owner_tag(int fd, uint64_t expected_tag,
                                             uint64_t new_tag) __attribute__((weak));

static uint64_t fdsan_owner_tag(int fd) {
    if (android_fdsan_get_owner_tag == NULL) {
        return 0;
    }
    return android_fdsan_get_owner_tag(fd);
}

static void fdsan_forget_owner(int fd) {
    if (fd < 0 || android_fdsan_exchange_owner_tag == NULL) {
        return;
    }
    const uint64_t tag = fdsan_owner_tag(fd);
    if (tag == 0) {
        return;
    }
    android_fdsan_exchange_owner_tag(fd, tag, 0);
}

int sys_open(const char *pathname, int flags, mode_t mode) {
    const int fd = (int)syscall(SYS_openat, AT_FDCWD, pathname, flags, mode);
    if (fd >= 0) {
        fdsan_forget_owner(fd);
    }
    return fd;
}

int sys_close(int fd) {
    if (fd < 0) {
        errno = EBADF;
        return -1;
    }
    if (android_fdsan_close_with_tag != NULL) {
        return android_fdsan_close_with_tag(fd, fdsan_owner_tag(fd));
    }
    return (int)syscall(SYS_close, fd);
}

int sys_dup2(int old_fd, int new_fd) {
    if (old_fd == new_fd) {
        if (old_fd < 0) {
            errno = EBADF;
            return -1;
        }
        if (syscall(SYS_fcntl, old_fd, F_GETFD) < 0) {
            return -1;
        }
        return old_fd;
    }
    const int result = (int)syscall(SYS_dup3, old_fd, new_fd, 0);
    if (result >= 0) {
        fdsan_forget_owner(new_fd);
    }
    return result;
}

void sys_fd_forget_owner(int fd) {
    fdsan_forget_owner(fd);
}

ssize_t sys_read(int fd, void *buf, size_t count) {
    return (ssize_t)syscall(SYS_read, fd, buf, count);
}

ssize_t sys_pread(int fd, void *buf, size_t count, off_t offset) {
    return (ssize_t)syscall(__NR_pread64, fd, buf, count, offset);
}

int sys_openat(int dirfd, const char *pathname, int flags, mode_t mode) {
    const int fd = (int)syscall(SYS_openat, dirfd, pathname, flags, mode);
    if (fd >= 0) {
        fdsan_forget_owner(fd);
    }
    return fd;
}

int sys_access(const char *pathname, int mode) {
    return (int)syscall(SYS_faccessat, AT_FDCWD, pathname, mode, 0);
}

int sys_faccessat(int dirfd, const char *pathname, int mode, int flags) {
    if (flags == 0) {
        return (int)syscall(SYS_faccessat, dirfd, pathname, mode);
    }
    const long result = syscall(SYS_faccessat2, dirfd, pathname, mode, flags);
    if (result != -1 || errno != ENOSYS) {
        return (int)result;
    }
    errno = ENOSYS;
    return -1;
}

int sys_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags) {
    return (int)syscall(SYS_newfstatat, dirfd, pathname, buf, flags);
}

int sys_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
              struct statx *buf) {
    return (int)syscall(SYS_statx, dirfd, pathname, flags, mask, buf);
}

int sys_statfs(const char *pathname, struct statfs *buf) {
    if (syscall(SYS_statfs, pathname, buf) != 0) {
        return -1;
    }
    buf->f_flags &= ~SYSCALL_UTIL_STATFS_VALID_FLAG;
    return 0;
}

int sys_statvfs(const char *pathname, struct statvfs *buf) {
    if (buf == NULL) {
        errno = EFAULT;
        return -1;
    }
    struct statfs raw;
    if (sys_statfs(pathname, &raw) != 0) {
        return -1;
    }
    buf->f_bsize = raw.f_bsize;
    buf->f_frsize = raw.f_frsize;
    buf->f_blocks = raw.f_blocks;
    buf->f_bfree = raw.f_bfree;
    buf->f_bavail = raw.f_bavail;
    buf->f_files = raw.f_files;
    buf->f_ffree = raw.f_ffree;
    buf->f_favail = raw.f_ffree;
    const uint64_t fsid = (uint64_t)(uint32_t)raw.f_fsid.__val[0] |
                          ((uint64_t)(uint32_t)raw.f_fsid.__val[1] << 32);
    buf->f_fsid = (unsigned long)fsid;
    buf->f_flag = raw.f_flags;
    buf->f_namemax = raw.f_namelen;
    return 0;
}

ssize_t sys_readlink(const char *pathname, char *buf, size_t bufsiz) {
    return (ssize_t)syscall(SYS_readlinkat, AT_FDCWD, pathname, buf, bufsiz);
}

ssize_t sys_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    return (ssize_t)syscall(SYS_readlinkat, dirfd, pathname, buf, bufsiz);
}

int sys_unlink(const char *pathname) {
    return (int)syscall(SYS_unlinkat, AT_FDCWD, pathname, 0);
}

int sys_unlinkat(int dirfd, const char *pathname, int flags) {
    return (int)syscall(SYS_unlinkat, dirfd, pathname, flags);
}

int sys_remove(const char *pathname) {
    if (sys_unlink(pathname) == 0) {
        return 0;
    }
    if (errno != EISDIR) {
        return -1;
    }
    return sys_rmdir(pathname);
}

int sys_rename(const char *oldpath, const char *newpath) {
    return (int)syscall(SYS_renameat, AT_FDCWD, oldpath, AT_FDCWD, newpath);
}

int sys_renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath) {
    return (int)syscall(SYS_renameat, olddirfd, oldpath, newdirfd, newpath);
}

int sys_renameat2(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                  unsigned int flags) {
    return (int)syscall(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags);
}

int sys_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev) {
    return (int)syscall(SYS_mknodat, dirfd, pathname, mode, dev);
}

int sys_mknod(const char *pathname, mode_t mode, dev_t dev) {
    return sys_mknodat(AT_FDCWD, pathname, mode, dev);
}

int sys_mkfifoat(int dirfd, const char *pathname, mode_t mode) {
    return sys_mknodat(dirfd, pathname, (mode & (mode_t)~S_IFMT) | S_IFIFO, 0);
}

int sys_mkfifo(const char *pathname, mode_t mode) {
    return sys_mkfifoat(AT_FDCWD, pathname, mode);
}

int sys_symlinkat(const char *target, int newdirfd, const char *linkpath) {
    return (int)syscall(SYS_symlinkat, target, newdirfd, linkpath);
}

int sys_symlink(const char *target, const char *linkpath) {
    return sys_symlinkat(target, AT_FDCWD, linkpath);
}

int sys_linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
               int flags) {
    return (int)syscall(SYS_linkat, olddirfd, oldpath, newdirfd, newpath, flags);
}

int sys_link(const char *oldpath, const char *newpath) {
    return sys_linkat(AT_FDCWD, oldpath, AT_FDCWD, newpath, 0);
}

int sys_mkdir(const char *pathname, mode_t mode) {
    return (int)syscall(SYS_mkdirat, AT_FDCWD, pathname, mode);
}

int sys_mkdirat(int dirfd, const char *pathname, mode_t mode) {
    return (int)syscall(SYS_mkdirat, dirfd, pathname, mode);
}

int sys_rmdir(const char *pathname) {
    return (int)syscall(SYS_unlinkat, AT_FDCWD, pathname, AT_REMOVEDIR);
}

int sys_chmod(const char *pathname, mode_t mode) {
    return (int)syscall(SYS_fchmodat, AT_FDCWD, pathname, mode, 0);
}

int sys_fchmod(int fd, mode_t mode) {
    return (int)syscall(SYS_fchmod, fd, mode);
}

int sys_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    if (flags == 0) {
        return (int)syscall(SYS_fchmodat, dirfd, pathname, mode);
    }
    const long result = syscall(SYS_fchmodat2, dirfd, pathname, mode, flags);
    if (result != -1 || errno != ENOSYS) {
        return (int)result;
    }
    errno = ENOSYS;
    return -1;
}

int sys_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group, int flags) {
    return (int)syscall(SYS_fchownat, dirfd, pathname, owner, group, flags);
}

int sys_chown(const char *pathname, uid_t owner, gid_t group) {
    return sys_fchownat(AT_FDCWD, pathname, owner, group, 0);
}

int sys_lchown(const char *pathname, uid_t owner, gid_t group) {
    return sys_fchownat(AT_FDCWD, pathname, owner, group, AT_SYMLINK_NOFOLLOW);
}

int sys_truncate(const char *pathname, off64_t length) {
    return (int)syscall(SYS_truncate, pathname, length);
}

int sys_utimensat(int dirfd, const char *pathname, const struct timespec times[2], int flags) {
    return (int)syscall(SYS_utimensat, dirfd, pathname, times, flags);
}

ssize_t sys_getxattr(const char *pathname, const char *name, void *value, size_t size) {
    return (ssize_t)syscall(SYS_getxattr, pathname, name, value, size);
}

ssize_t sys_lgetxattr(const char *pathname, const char *name, void *value, size_t size) {
    return (ssize_t)syscall(SYS_lgetxattr, pathname, name, value, size);
}

ssize_t sys_setxattr(const char *pathname, const char *name, const void *value, size_t size,
                     int flags) {
    return (ssize_t)syscall(SYS_setxattr, pathname, name, value, size, flags);
}

ssize_t sys_lsetxattr(const char *pathname, const char *name, const void *value, size_t size,
                      int flags) {
    return (ssize_t)syscall(SYS_lsetxattr, pathname, name, value, size, flags);
}

ssize_t sys_listxattr(const char *pathname, char *list, size_t size) {
    return (ssize_t)syscall(SYS_listxattr, pathname, list, size);
}

ssize_t sys_llistxattr(const char *pathname, char *list, size_t size) {
    return (ssize_t)syscall(SYS_llistxattr, pathname, list, size);
}

int sys_removexattr(const char *pathname, const char *name) {
    return (int)syscall(SYS_removexattr, pathname, name);
}

int sys_lremovexattr(const char *pathname, const char *name) {
    return (int)syscall(SYS_lremovexattr, pathname, name);
}

int sys_inotify_add_watch(int fd, const char *pathname, uint32_t mask) {
    return (int)syscall(SYS_inotify_add_watch, fd, pathname, mask);
}

int sys_mount(const char *source, const char *target, const char *filesystem_type,
              unsigned long flags, const void *data) {
    return (int)syscall(SYS_mount, source, target, filesystem_type, flags, data);
}

int sys_umount2(const char *target, int flags) {
    return (int)syscall(SYS_umount2, target, flags);
}

int sys_chroot(const char *pathname) {
    return (int)syscall(SYS_chroot, pathname);
}

int sys_acct(const char *pathname) {
    return (int)syscall(SYS_acct, pathname);
}

int sys_swapon(const char *pathname, int flags) {
    return (int)syscall(SYS_swapon, pathname, flags);
}

int sys_swapoff(const char *pathname) {
    return (int)syscall(SYS_swapoff, pathname);
}

int sys_quotactl(int cmd, const char *special, int id, void *addr) {
    return (int)syscall(SYS_quotactl, cmd, special, id, addr);
}

int sys_chdir(const char *pathname) {
    return (int)syscall(SYS_chdir, pathname);
}

char *sys_getcwd(char *buf, size_t size) {
    if (buf == NULL) {
        if (size == 0) {
            size = 4096;
        }
        if (size > SYSCALL_UTIL_MAX_GETCWD_ALLOCATION) {
            size = SYSCALL_UTIL_MAX_GETCWD_ALLOCATION;
        }
        char *allocated = (char *)malloc(size);
        if (allocated == NULL) {
            errno = ENOMEM;
            return NULL;
        }
        const long ret = syscall(SYS_getcwd, allocated, size);
        if (ret < 0) {
            free(allocated);
            return NULL;
        }
        return allocated;
    }

    const long ret = syscall(SYS_getcwd, buf, size);
    if (ret < 0) {
        return NULL;
    }
    return buf;
}

int sys_execve(const char *pathname, char *const argv[], char *const envp[]) {
    return (int)syscall(SYS_execve, pathname, argv, envp);
}
