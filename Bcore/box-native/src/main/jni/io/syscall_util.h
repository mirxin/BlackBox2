#ifndef BOX_IO_SYSCALL_UTIL_H
#define BOX_IO_SYSCALL_UTIL_H

#include <errno.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <sys/vfs.h>
#include <time.h>
#include <unistd.h>

// 裸 syscall 降级实现。
//
// 这些 libc 函数正在被 inline hook：trampoline 尚未发布时（安装窗口、hook 失败）
// 再调 libc 同名函数会重入 hook 本体。走 syscall 完全绕开这条路径。
namespace box::io {

// 没有等价 syscall 时的兜底（正常不会走到）。
inline int unsupported() {
    errno = ENOSYS;
    return -1;
}

int sys_open(const char *pathname, int flags, mode_t mode);
int sys_close(int fd);
ssize_t sys_read(int fd, void *buf, size_t count);
// pread 的裸 syscall 降级。inline 配置下 libc 的 pread/pread64 会被 crc 的
// 内存读 hook 拦下，execve 检查可执行文件的整条路径都必须绕开它。
ssize_t sys_pread(int fd, void *buf, size_t count, off_t offset);
int sys_openat(int dirfd, const char *pathname, int flags, mode_t mode);

int sys_access(const char *pathname, int mode);
int sys_faccessat(int dirfd, const char *pathname, int mode, int flags);
int sys_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);
int sys_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
              struct statx *buf);
int sys_statfs(const char *pathname, struct statfs *buf);
// 内核没有 statvfs，由 statfs 转换，与 bionic 内联实现一致。
int sys_statvfs(const char *pathname, struct statvfs *buf);

ssize_t sys_readlink(const char *pathname, char *buf, size_t bufsiz);
ssize_t sys_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz);
int sys_unlink(const char *pathname);
int sys_unlinkat(int dirfd, const char *pathname, int flags);
int sys_remove(const char *pathname);
int sys_rename(const char *oldpath, const char *newpath);
int sys_renameat(int olddirfd, const char *oldpath, int newdirfd,
                 const char *newpath);
int sys_renameat2(int olddirfd, const char *oldpath, int newdirfd,
                  const char *newpath, unsigned int flags);
int sys_mknod(const char *pathname, mode_t mode, dev_t dev);
int sys_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev);
// FIFO 就是 mknodat 的 S_IFIFO 形式，与 bionic mkfifoat 的实现一致。
int sys_mkfifo(const char *pathname, mode_t mode);
int sys_mkfifoat(int dirfd, const char *pathname, mode_t mode);
int sys_symlink(const char *target, const char *linkpath);
int sys_symlinkat(const char *target, int newdirfd, const char *linkpath);
int sys_link(const char *oldpath, const char *newpath);
int sys_linkat(int olddirfd, const char *oldpath, int newdirfd,
               const char *newpath, int flags);

int sys_mkdir(const char *pathname, mode_t mode);
int sys_mkdirat(int dirfd, const char *pathname, mode_t mode);
int sys_rmdir(const char *pathname);

int sys_chmod(const char *pathname, mode_t mode);
int sys_fchmod(int fd, mode_t mode);
int sys_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);

int sys_chown(const char *pathname, uid_t owner, gid_t group);
int sys_lchown(const char *pathname, uid_t owner, gid_t group);
int sys_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                 int flags);
int sys_truncate(const char *pathname, off64_t length);
int sys_utimensat(int dirfd, const char *pathname,
                  const struct timespec times[2], int flags);

ssize_t sys_getxattr(const char *pathname, const char *name, void *value,
                     size_t size);
ssize_t sys_lgetxattr(const char *pathname, const char *name, void *value,
                      size_t size);
ssize_t sys_setxattr(const char *pathname, const char *name, const void *value,
                     size_t size, int flags);
ssize_t sys_lsetxattr(const char *pathname, const char *name, const void *value,
                      size_t size, int flags);
ssize_t sys_listxattr(const char *pathname, char *list, size_t size);
ssize_t sys_llistxattr(const char *pathname, char *list, size_t size);
int sys_removexattr(const char *pathname, const char *name);
int sys_lremovexattr(const char *pathname, const char *name);
int sys_inotify_add_watch(int fd, const char *pathname, uint32_t mask);

// 挂载 / 命名空间 / 配额 / 记账：没有任何 libc 内部路径可依赖，只能直接下发。
int sys_mount(const char *source, const char *target, const char *filesystem_type,
              unsigned long flags, const void *data);
int sys_umount2(const char *target, int flags);
int sys_chroot(const char *pathname);
int sys_acct(const char *pathname);
int sys_swapon(const char *pathname, int flags);
int sys_swapoff(const char *pathname);
int sys_quotactl(int cmd, const char *special, int id, void *addr);

int sys_chdir(const char *pathname);
// 返回 buf（调用者提供）或 malloc 的缓冲区（buf == nullptr），失败返回 nullptr。
char *sys_getcwd(char *buf, size_t size);

// 无 trampoline 时的 execve 降级实现。成功不返回，失败返回 -1 并设置 errno。
int sys_execve(const char *pathname, char *const argv[], char *const envp[]);

}  // namespace box::io

#endif  // BOX_IO_SYSCALL_UTIL_H
