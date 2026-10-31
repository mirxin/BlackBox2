#ifndef BOX_IO_SYSCALL_UTIL_H
#define BOX_IO_SYSCALL_UTIL_H

#include <errno.h>
#include <sys/stat.h>
#include <sys/types.h>

// 直接走 syscall 的降级实现。
//
// 为什么不调用 libc 同名函数：这些函数正在被 Dobby inline hook，
// 在 trampoline 尚未发布（例如安装窗口、Hook 失败）时直接调用 libc
// 会再次进入 hook 本体，造成递归或读到空指针。走 syscall 可以完全绕开。
namespace box::io {

// 无 trampoline 且没有等价 syscall 时的兜底返回值（正常不会走到）。
inline int unsupported() {
    errno = ENOSYS;
    return -1;
}

inline ssize_t unsupported_size() {
    errno = ENOSYS;
    return -1;
}

int sys_open(const char *pathname, int flags, mode_t mode);
int sys_close(int fd);
ssize_t sys_read(int fd, void *buf, size_t count);
int sys_openat(int dirfd, const char *pathname, int flags, mode_t mode);

int sys_access(const char *pathname, int mode);
int sys_faccessat(int dirfd, const char *pathname, int mode, int flags);
int sys_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);

ssize_t sys_readlink(const char *pathname, char *buf, size_t bufsiz);
ssize_t sys_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz);
int sys_unlink(const char *pathname);
int sys_unlinkat(int dirfd, const char *pathname, int flags);
int sys_remove(const char *pathname);
int sys_rename(const char *oldpath, const char *newpath);
int sys_renameat(int olddirfd, const char *oldpath, int newdirfd,
                 const char *newpath);

int sys_mkdir(const char *pathname, mode_t mode);
int sys_mkdirat(int dirfd, const char *pathname, mode_t mode);
int sys_rmdir(const char *pathname);

int sys_chmod(const char *pathname, mode_t mode);
int sys_fchmod(int fd, mode_t mode);
int sys_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);

int sys_chdir(const char *pathname);
// 返回 buf（调用者提供）或 malloc 的缓冲区（buf == nullptr），失败返回 nullptr。
char *sys_getcwd(char *buf, size_t size);

// 无 trampoline 时的 execve 降级实现。成功不返回，失败返回 -1 并设置 errno。
int sys_execve(const char *pathname, char *const argv[], char *const envp[]);

}  // namespace box::io

#endif  // BOX_IO_SYSCALL_UTIL_H
