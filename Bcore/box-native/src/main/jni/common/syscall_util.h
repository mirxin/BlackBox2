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
#ifndef BOX_COMMON_SYSCALL_UTIL_H
#define BOX_COMMON_SYSCALL_UTIL_H

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#endif

int sys_open(const char *pathname, int flags, mode_t mode);
// open/close/dup2 must clear stale bionic fdsan owner tags.
int sys_close(int fd);
int sys_dup2(int old_fd, int new_fd);
void sys_fd_forget_owner(int fd);

ssize_t sys_read(int fd, void *buf, size_t count);
ssize_t sys_pread(int fd, void *buf, size_t count, off_t offset);
int sys_openat(int dirfd, const char *pathname, int flags, mode_t mode);

int sys_access(const char *pathname, int mode);
int sys_faccessat(int dirfd, const char *pathname, int mode, int flags);
int sys_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);
int sys_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
              struct statx *buf);
int sys_statfs(const char *pathname, struct statfs *buf);
int sys_statvfs(const char *pathname, struct statvfs *buf);

ssize_t sys_readlink(const char *pathname, char *buf, size_t bufsiz);
ssize_t sys_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz);
int sys_unlink(const char *pathname);
int sys_unlinkat(int dirfd, const char *pathname, int flags);
int sys_remove(const char *pathname);
int sys_rename(const char *oldpath, const char *newpath);
int sys_renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath);
int sys_renameat2(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                  unsigned int flags);
int sys_mknod(const char *pathname, mode_t mode, dev_t dev);
int sys_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev);
int sys_mkfifo(const char *pathname, mode_t mode);
int sys_mkfifoat(int dirfd, const char *pathname, mode_t mode);
int sys_symlink(const char *target, const char *linkpath);
int sys_symlinkat(const char *target, int newdirfd, const char *linkpath);
int sys_link(const char *oldpath, const char *newpath);
int sys_linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
               int flags);

int sys_mkdir(const char *pathname, mode_t mode);
int sys_mkdirat(int dirfd, const char *pathname, mode_t mode);
int sys_rmdir(const char *pathname);

int sys_chmod(const char *pathname, mode_t mode);
int sys_fchmod(int fd, mode_t mode);
int sys_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);

int sys_chown(const char *pathname, uid_t owner, gid_t group);
int sys_lchown(const char *pathname, uid_t owner, gid_t group);
int sys_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group, int flags);
int sys_truncate(const char *pathname, off64_t length);
int sys_utimensat(int dirfd, const char *pathname, const struct timespec times[2],
                  int flags);

ssize_t sys_getxattr(const char *pathname, const char *name, void *value, size_t size);
ssize_t sys_lgetxattr(const char *pathname, const char *name, void *value, size_t size);
ssize_t sys_setxattr(const char *pathname, const char *name, const void *value, size_t size,
                     int flags);
ssize_t sys_lsetxattr(const char *pathname, const char *name, const void *value, size_t size,
                      int flags);
ssize_t sys_listxattr(const char *pathname, char *list, size_t size);
ssize_t sys_llistxattr(const char *pathname, char *list, size_t size);
int sys_removexattr(const char *pathname, const char *name);
int sys_lremovexattr(const char *pathname, const char *name);
int sys_inotify_add_watch(int fd, const char *pathname, uint32_t mask);

int sys_mount(const char *source, const char *target, const char *filesystem_type,
              unsigned long flags, const void *data);
int sys_umount2(const char *target, int flags);
int sys_chroot(const char *pathname);
int sys_acct(const char *pathname);
int sys_swapon(const char *pathname, int flags);
int sys_swapoff(const char *pathname);
int sys_quotactl(int cmd, const char *special, int id, void *addr);

int sys_chdir(const char *pathname);
char *sys_getcwd(char *buf, size_t size);

int sys_execve(const char *pathname, char *const argv[], char *const envp[]);

#ifdef __cplusplus
}
#endif

#endif
