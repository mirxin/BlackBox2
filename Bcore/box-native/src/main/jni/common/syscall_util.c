#include "common/syscall_util.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <unistd.h>

// Android 的 statfs 结果里这一位置位表示 f_flags 不可信；用户在 hook 里拿到它再做
// 判断会误判，所以统一清掉。
#define SYSCALL_UTIL_STATFS_VALID_FLAG 0x0020u

// getcwd 的 malloc 上限：路径本身硬限在 PATH_MAX 内，更大的 size 只可能是坏参数，
// 不设上限会被要求分配几十 GB。
#define SYSCALL_UTIL_MAX_GETCWD_ALLOCATION (1u << 20)

// ---------------------------------------------------------------------------
// fdsan
// ---------------------------------------------------------------------------
//
// bionic 的 fdsan 在用户态维护一张稀疏表（fd 号 -> uint64 属主 tag），检查点是
// android_fdsan_close_with_tag / _exchange_owner_tag 里的 CAS。语义（AOSP
// libc/bionic/fdsan.cpp）：
//
//   * 表项为 0 表示 unowned，任何调用方都可以认领；
//   * 表项非 0 表示「某个用户态对象持有这个 fd 号」，只有交出同一个 tag 才能关；
//   * 关不上时 fdsan_error() 在 ANDROID_FDSAN_ERROR_LEVEL_FATAL（应用默认级别）下
//     直接 async_safe_fatal，进程当场 abort。
//
// 关键点：**只有 libc 的 close() 会清表**（设备上的 close 就是
// `mov x1, xzr; bl android_fdsan_close_with_tag@plt`）。裸 syscall(SYS_close) 绕开
// 它，内核关了 fd 但表项留着。fd 号随即被复用后，谁来认领都会撞上这条陈旧记录，报
// 「failed to exchange ownership of file descriptor: fd N is owned by Parcel 0x..,
// was expected to be unowned」并 abort —— 崩溃点跟真正写坏表的地方毫无关系。
//
// 本库大量使用裸 syscall（不能调已 hook 的 libc 符号），因此关闭必须显式走下面这条
// 路径：先读属主 tag，非 0 就用 close_with_tag 把 tag 交出去再关。
//
// 符号是 API 29 才有的（minSdk 23），统一按 weak 引用：弱符号地址在动态链接期解析，
// 未定义时是 0，可以安全判空（aarch64 上编译器读 GOT 槽再 cbnz，不会走 PLT）。
extern uint64_t android_fdsan_get_owner_tag(int fd) __attribute__((weak));
extern int android_fdsan_close_with_tag(int fd, uint64_t tag) __attribute__((weak));
extern void android_fdsan_exchange_owner_tag(int fd, uint64_t expected_tag,
                                             uint64_t new_tag) __attribute__((weak));

// fd 当前的属主 tag；没有 fdsan（API < 29）或 fd 无效时返回 0。
//
// 注意：bionic 的 android_fdsan_get_owner_tag 是这三个入口里**唯一不判 vforked 的**
// 那个（close_with_tag / exchange_owner_tag / set_error_level 都在开头
// `if (__get_thread()->is_vforked())` 提前返回）。表项超过 inline 的 128 个时，
// FdTableImpl::at 会 getrlimit + mmap 出溢出表 —— 那一步在 vfork 子进程里做会写进
// 父进程的地址空间。因此本函数只用于「正常进程上下文」，exec 路径里 vfork 子进程的
// 关闭不该走到溢出表（fd 号在 0..127 内直接返回内联表项，不分配）。
// 同理 exchange_owner_tag 在 vfork 子进程里是 no-op，fdsan_forget_owner 因此天然安全。
static uint64_t fdsan_owner_tag(int fd) {
    if (android_fdsan_get_owner_tag == NULL) {
        return 0;
    }
    return android_fdsan_get_owner_tag(fd);
}

// 把 fd 号这一格的属主记录清回 unowned，用于「即将复用这个 fd 号」的场合。
//
// 不能用 close_with_tag 代替：那会真的关掉 fd。这里只是让 tag 表的记录失主，表格
// 与内核状态就此脱钩 —— 之后 dup2 覆盖该号、或新 open 拿到该号时都不会再撞到别人
// 的 tag。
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
        // 内核刚分给我们的号，在用户态 tag 表里可能还留着上一个属主（见上面 fdsan
        // 那一节）。所有拿到「新 fd」的代码都假定它是 unowned，这里就地抹平。
        fdsan_forget_owner(fd);
    }
    return fd;
}

int sys_close(int fd) {
    // close_with_tag 的返回值与裸 close 一致：0 成功，-1 置 errno。
    if (android_fdsan_close_with_tag != NULL) {
        return android_fdsan_close_with_tag(fd, fdsan_owner_tag(fd));
    }
    return (int)syscall(SYS_close, fd);
}

int sys_dup2(int old_fd, int new_fd) {
    if (old_fd == new_fd) {
        // 与 dup2 语义一致：同号且有效时原样返回，且**不**关闭它。
        if (old_fd < 0) {
            errno = EBADF;
            return -1;
        }
        return old_fd;
    }
    // 先摘掉 new_fd 上的陈旧 tag：内核马上会用 old_fd 的文件覆盖这个号，旧 tag 的
    // 属主（Parcel / 某个 unique_fd）之后 close 同一号就会撞车。
    fdsan_forget_owner(new_fd);
    return (int)syscall(SYS_dup3, old_fd, new_fd, 0);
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
    return (int)syscall(SYS_faccessat, dirfd, pathname, mode, flags);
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
    buf->f_fsid = raw.f_fsid.__val[0] | ((uint64_t)(unsigned)raw.f_fsid.__val[1] << 32);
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
    return (int)syscall(SYS_fchmodat, dirfd, pathname, mode, flags);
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
