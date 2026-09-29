#ifndef BOX_IO_IO_HOOKS_H
#define BOX_IO_IO_HOOKS_H

#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

// 所有 Hook 本体的声明。
// 安装代码只依赖本头文件，Hook 实现按类拆分到 hooks_*.cpp，
// 避免单个文件过长。
namespace box::io {

// hooks_open.cpp
int hooked_open(const char *pathname, int flags, ...);
int hooked_openat(int dirfd, const char *pathname, int flags, ...);
FILE *hooked_fopen(const char *pathname, const char *mode);

// hooks_stat.cpp
int hooked_access(const char *pathname, int mode);
int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags);
int hooked_stat(const char *pathname, struct stat *buf);
int hooked_lstat(const char *pathname, struct stat *buf);
int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags);

// hooks_fs.cpp
int hooked_unlink(const char *pathname);
int hooked_unlinkat(int dirfd, const char *pathname, int flags);
int hooked_remove(const char *pathname);
int hooked_rename(const char *oldpath, const char *newpath);
int hooked_renameat(int olddirfd, const char *oldpath, int newdirfd,
                    const char *newpath);
int hooked_mkdir(const char *pathname, mode_t mode);
int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode);
int hooked_rmdir(const char *pathname);

// hooks_perm.cpp
int hooked_chmod(const char *pathname, mode_t mode);
int hooked_fchmod(int fd, mode_t mode);
int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags);
char *hooked_realpath(const char *path, char *resolved);

}  // namespace box::io

#endif  // BOX_IO_IO_HOOKS_H
