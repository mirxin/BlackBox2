#ifndef BOX_IO_IO_HOOKS_H
#define BOX_IO_IO_HOOKS_H

#include "io_types.h"

// 所有 Hook 本体的声明。
// 安装代码只依赖本头文件，Hook 实现按类拆分到 hooks_*.cpp，
// 避免单个文件过长。
namespace box::io {

// ---- hooks_open.cpp ----
int hooked_open(const char *pathname, int flags, ...);
int hooked_openat(int dirfd, const char *pathname, int flags, ...);
int hooked_open2(const char *pathname, int flags);
int hooked_openat2(int dirfd, const char *pathname, int flags);
FILE *hooked_fopen(const char *pathname, const char *mode);
FILE *hooked_freopen(const char *pathname, const char *mode, FILE *stream);
int hooked_creat(const char *pathname, mode_t mode);

// ---- hooks_stat.cpp ----
int hooked_access(const char *pathname, int mode);
int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags);
int hooked_stat(const char *pathname, struct stat *buf);
int hooked_lstat(const char *pathname, struct stat *buf);
int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);
int hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                 struct statx *buf);
int hooked_statfs(const char *pathname, struct statfs *buf);
int hooked_statvfs(const char *pathname, struct statvfs *buf);
long hooked_pathconf(const char *pathname, int name);

// ---- hooks_dir.cpp ----
DIR *hooked_opendir(const char *pathname);
int hooked_scandir(const char *pathname, struct dirent ***name_list,
                   int (*filter)(const struct dirent *),
                   int (*compar)(const struct dirent **, const struct dirent **));
int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                     int (*filter)(const struct dirent *),
                     int (*compar)(const struct dirent **, const struct dirent **));

// ---- hooks_link.cpp ----
int hooked_link(const char *oldpath, const char *newpath);
int hooked_linkat(int olddirfd, const char *oldpath, int newdirfd,
                  const char *newpath, int flags);
int hooked_symlink(const char *target, const char *linkpath);
int hooked_symlinkat(const char *target, int newdirfd, const char *linkpath);
ssize_t hooked_readlink(const char *pathname, char *buf, size_t bufsiz);
ssize_t hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz);
ssize_t hooked_readlink_chk(const char *pathname, char *buf, size_t bufsiz,
                            size_t buflen);
ssize_t hooked_readlinkat_chk(int dirfd, const char *pathname, char *buf,
                              size_t bufsiz, size_t buflen);

// ---- hooks_meta.cpp ----
int hooked_chown(const char *pathname, uid_t owner, gid_t group);
int hooked_lchown(const char *pathname, uid_t owner, gid_t group);
int hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                    int flags);
int hooked_utime(const char *pathname, const struct utimbuf *times);
int hooked_utimes(const char *pathname, const struct timeval times[2]);
int hooked_lutimes(const char *pathname, const struct timeval times[2]);
int hooked_futimesat(int dirfd, const char *pathname,
                     const struct timeval times[2]);
int hooked_utimensat(int dirfd, const char *pathname,
                     const struct timespec times[2], int flags);
int hooked_truncate(const char *pathname, off64_t length);

// ---- hooks_fs.cpp ----
int hooked_unlink(const char *pathname);
int hooked_unlinkat(int dirfd, const char *pathname, int flags);
int hooked_remove(const char *pathname);
int hooked_rename(const char *oldpath, const char *newpath);
int hooked_renameat(int olddirfd, const char *oldpath, int newdirfd,
                    const char *newpath);
int hooked_renameat2(int olddirfd, const char *oldpath, int newdirfd,
                     const char *newpath, unsigned int flags);
int hooked_mkdir(const char *pathname, mode_t mode);
int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode);
int hooked_rmdir(const char *pathname);
int hooked_mknod(const char *pathname, mode_t mode, dev_t dev);
int hooked_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev);
int hooked_mkfifo(const char *pathname, mode_t mode);
int hooked_mkfifoat(int dirfd, const char *pathname, mode_t mode);

// ---- hooks_perm.cpp ----
int hooked_chmod(const char *pathname, mode_t mode);
int hooked_fchmod(int fd, mode_t mode);
int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);
char *hooked_realpath(const char *path, char *resolved);

// ---- hooks_cwd.cpp ----
int hooked_chdir(const char *pathname);
char *hooked_getcwd(char *buf, size_t size);
char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen);

// ---- hooks_exec.cpp ----
// 只 hook execve 一个符号：bionic 的 execv/execvp/execvpe/execl*/fexecve 以及
// posix_spawn 最终都会调用它。
int hooked_execve(const char *pathname, char *const argv[], char *const envp[]);
// 安装 hook 之前调用一次：定位 shim、读环境变量、发布重定向快照。
// execve hook 运行在 vfork 子进程里，不能分配内存/取锁，所以准备全部提前做。
void prepare_exec_hook();

// ---- hooks_xattr.cpp ----
ssize_t hooked_getxattr(const char *pathname, const char *name, void *value,
                        size_t size);
ssize_t hooked_lgetxattr(const char *pathname, const char *name, void *value,
                         size_t size);
ssize_t hooked_setxattr(const char *pathname, const char *name, const void *value,
                        size_t size, int flags);
ssize_t hooked_lsetxattr(const char *pathname, const char *name, const void *value,
                         size_t size, int flags);
ssize_t hooked_listxattr(const char *pathname, char *list, size_t size);
ssize_t hooked_llistxattr(const char *pathname, char *list, size_t size);
int hooked_removexattr(const char *pathname, const char *name);
int hooked_lremovexattr(const char *pathname, const char *name);
int hooked_inotify_add_watch(int fd, const char *pathname, uint32_t mask);

}  // namespace box::io

#endif  // BOX_IO_IO_HOOKS_H
