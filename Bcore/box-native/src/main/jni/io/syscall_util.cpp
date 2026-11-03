#include "syscall_util.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace box::io {
namespace {

// 内核在 statfs->f_flags 里塞的私有标志位，bionic 不对上层暴露。
constexpr unsigned long kStatfsValidFlag = 0x0020;

}  // namespace

int sys_open(const char *pathname, int flags, mode_t mode) {
    return static_cast<int>(syscall(SYS_openat, AT_FDCWD, pathname, flags, mode));
}

int sys_close(int fd) {
    return static_cast<int>(syscall(SYS_close, fd));
}

ssize_t sys_read(int fd, void *buf, size_t count) {
    return syscall(SYS_read, fd, buf, count);
}

ssize_t sys_pread(int fd, void *buf, size_t count, off_t offset) {
    return syscall(__NR_pread64, fd, buf, count, offset);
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

int sys_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
              struct statx *buf) {
    return static_cast<int>(syscall(SYS_statx, dirfd, pathname, flags, mask, buf));
}

// 内核的 f_flags 里带一个私有 ST_VALID 位，bionic 在返回前会清掉，这里保持一致。
int sys_statfs(const char *pathname, struct statfs *buf) {
    if (syscall(SYS_statfs, pathname, buf) != 0) {
        return -1;
    }
    buf->f_flags &= ~kStatfsValidFlag;
    return 0;
}

int sys_statvfs(const char *pathname, struct statvfs *buf) {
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
    buf->f_fsid = raw.f_fsid.__val[0] |
                  static_cast<uint64_t>(raw.f_fsid.__val[1]) << 32;
    buf->f_flag = raw.f_flags;
    buf->f_namemax = raw.f_namelen;
    return 0;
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

int sys_renameat2(int olddirfd, const char *oldpath, int newdirfd,
                  const char *newpath, unsigned int flags) {
    return static_cast<int>(
        syscall(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags));
}

int sys_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev) {
    return static_cast<int>(syscall(SYS_mknodat, dirfd, pathname, mode, dev));
}

int sys_mknod(const char *pathname, mode_t mode, dev_t dev) {
    return sys_mknodat(AT_FDCWD, pathname, mode, dev);
}

int sys_mkfifoat(int dirfd, const char *pathname, mode_t mode) {
    return sys_mknodat(dirfd, pathname, (mode & ~S_IFMT) | S_IFIFO, 0);
}

int sys_mkfifo(const char *pathname, mode_t mode) {
    return sys_mkfifoat(AT_FDCWD, pathname, mode);
}

int sys_symlinkat(const char *target, int newdirfd, const char *linkpath) {
    return static_cast<int>(syscall(SYS_symlinkat, target, newdirfd, linkpath));
}

int sys_symlink(const char *target, const char *linkpath) {
    return sys_symlinkat(target, AT_FDCWD, linkpath);
}

int sys_linkat(int olddirfd, const char *oldpath, int newdirfd,
               const char *newpath, int flags) {
    return static_cast<int>(
        syscall(SYS_linkat, olddirfd, oldpath, newdirfd, newpath, flags));
}

int sys_link(const char *oldpath, const char *newpath) {
    return sys_linkat(AT_FDCWD, oldpath, AT_FDCWD, newpath, 0);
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

// arm64 没有 chown/lchown/fchown 系统调用，bionic 本身就只用 fchownat 实现。
int sys_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                 int flags) {
    return static_cast<int>(
        syscall(SYS_fchownat, dirfd, pathname, owner, group, flags));
}

int sys_chown(const char *pathname, uid_t owner, gid_t group) {
    return sys_fchownat(AT_FDCWD, pathname, owner, group, 0);
}

int sys_lchown(const char *pathname, uid_t owner, gid_t group) {
    return sys_fchownat(AT_FDCWD, pathname, owner, group, AT_SYMLINK_NOFOLLOW);
}

int sys_truncate(const char *pathname, off64_t length) {
    return static_cast<int>(syscall(SYS_truncate, pathname, length));
}

int sys_utimensat(int dirfd, const char *pathname,
                  const struct timespec times[2], int flags) {
    return static_cast<int>(syscall(SYS_utimensat, dirfd, pathname, times, flags));
}

ssize_t sys_getxattr(const char *pathname, const char *name, void *value,
                     size_t size) {
    return syscall(SYS_getxattr, pathname, name, value, size);
}

ssize_t sys_lgetxattr(const char *pathname, const char *name, void *value,
                      size_t size) {
    return syscall(SYS_lgetxattr, pathname, name, value, size);
}

ssize_t sys_setxattr(const char *pathname, const char *name, const void *value,
                     size_t size, int flags) {
    return syscall(SYS_setxattr, pathname, name, value, size, flags);
}

ssize_t sys_lsetxattr(const char *pathname, const char *name, const void *value,
                      size_t size, int flags) {
    return syscall(SYS_lsetxattr, pathname, name, value, size, flags);
}

ssize_t sys_listxattr(const char *pathname, char *list, size_t size) {
    return syscall(SYS_listxattr, pathname, list, size);
}

ssize_t sys_llistxattr(const char *pathname, char *list, size_t size) {
    return syscall(SYS_llistxattr, pathname, list, size);
}

int sys_removexattr(const char *pathname, const char *name) {
    return static_cast<int>(syscall(SYS_removexattr, pathname, name));
}

int sys_lremovexattr(const char *pathname, const char *name) {
    return static_cast<int>(syscall(SYS_lremovexattr, pathname, name));
}

int sys_inotify_add_watch(int fd, const char *pathname, uint32_t mask) {
    return static_cast<int>(syscall(SYS_inotify_add_watch, fd, pathname, mask));
}

int sys_mount(const char *source, const char *target, const char *filesystem_type,
              unsigned long flags, const void *data) {
    return static_cast<int>(syscall(SYS_mount, source, target, filesystem_type,
                                    flags, data));
}

int sys_umount2(const char *target, int flags) {
    return static_cast<int>(syscall(SYS_umount2, target, flags));
}

int sys_chroot(const char *pathname) {
    return static_cast<int>(syscall(SYS_chroot, pathname));
}

int sys_acct(const char *pathname) {
    return static_cast<int>(syscall(SYS_acct, pathname));
}

int sys_swapon(const char *pathname, int flags) {
    return static_cast<int>(syscall(SYS_swapon, pathname, flags));
}

int sys_swapoff(const char *pathname) {
    return static_cast<int>(syscall(SYS_swapoff, pathname));
}

int sys_quotactl(int cmd, const char *special, int id, void *addr) {
    return static_cast<int>(syscall(SYS_quotactl, cmd, special, id, addr));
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
        // 内核把路径长度硬限在 PATH_MAX 以内，超过这个量级的 size 只可能来自
        // 调用方的坏参数（例如把 -1 当 size 传进来）。直接按上限截断分配，
        // 避免一次 malloc 几十 GB 把整个进程拖进 OOM/地址空间碎片。
        constexpr size_t kMaxGetcwdAllocation = 1u << 20;
        if (size > kMaxGetcwdAllocation) {
            size = kMaxGetcwdAllocation;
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
