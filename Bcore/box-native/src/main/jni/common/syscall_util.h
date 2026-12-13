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

// 裸 syscall 降级：这些 libc 函数正被 inline hook，trampoline 未发布时调同名函数会重入。

int sys_open(const char *pathname, int flags, mode_t mode);

// 关闭 fd。**不是** `syscall(SYS_close)` 的裸封装：bionic 的 fdsan 在用户态维护一张
// 「fd 号 -> 属主 tag」表，只有 libc 的 close()（内部走 android_fdsan_close_with_tag）
// 才会把这一格清回 unowned。裸 syscall 关闭会留下陈旧 tag，fd 号被复用时任何
// `close_with_tag(fd, 0)`（libbase 的 unique_fd、unwindstack、Parcel 都这么写）都会
// 立刻 fatal abort。所以这里先查属主 tag，非 0 时用 close_with_tag 交出所有权再关。
int sys_close(int fd);

// 等价 dup2()，但先把 new_fd 这一格的陈旧 fdsan tag 清掉。bionic 的 dup2/dup3 只维护
// fdtrack，完全不碰 fdsan 表：dup 覆盖一个带 tag 的 fd 号时，tag 会原样留给新文件，
// 之后原属主 close 它就会命中别人的 fd。不能直接用 dup2/dup3 的场合（trampoline 未
// 发布）用这个。
int sys_dup2(int old_fd, int new_fd);

// 把 fd 号这一格的 fdsan 属主记录清回 unowned（不关闭 fd）。
//
// 给 close 的 hook 用：bionic 的 close() 内部固定以「expected_tag = 0」调
// android_fdsan_close_with_tag，只要这一格挂着任何属主 tag（dup2 覆盖、裸 syscall
// 关闭、属主对象没按 tag 关都会留下），close() 就会 fdsan_error 并 abort —— 崩在
// 完全无关的调用方身上。hook 里先调本函数再转交原函数，既不影响正常属主（它们的
// tag 被清成 unowned 后 close 同样成功），又把这类陈旧记录就地抹平。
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

#endif  // BOX_COMMON_SYSCALL_UTIL_H
