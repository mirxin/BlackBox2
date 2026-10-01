#ifndef BOX_IO_IO_TYPES_H
#define BOX_IO_IO_TYPES_H

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/vfs.h>
#include <time.h>
#include <utime.h>

// libc 中被 hook 的原始函数类型。
//
// 只保留基础符号：arm64(LP64) 上 xxx64 变体（stat64/creat64/scandir64/...）
// 基本是基础函数的薄封装或别名，重复 Hook 同一地址会失败，因此交给基础函数覆盖。
// 唯一例外是 truncate：bionic 通过 __RENAME(truncate64) 让调用者直接引用
// truncate64 符号，所以这里 hook 的是 truncate64。
namespace box::io {

// ---- 打开/创建 ----
using OpenFunc = int (*)(const char *, int, ...);
using OpenAtFunc = int (*)(int, const char *, int, ...);
using Open2Func = int (*)(const char *, int);
using OpenAt2Func = int (*)(int, const char *, int);
using FopenFunc = FILE *(*)(const char *, const char *);
using FreopenFunc = FILE *(*)(const char *, const char *, FILE *);
using CreatFunc = int (*)(const char *, mode_t);

// ---- 状态/访问/文件系统信息 ----
using AccessFunc = int (*)(const char *, int);
using FaccessatFunc = int (*)(int, const char *, int, int);
using StatFunc = int (*)(const char *, struct stat *);
using LstatFunc = int (*)(const char *, struct stat *);
using FstatatFunc = int (*)(int, const char *, struct stat *, int);
using StatxFunc = int (*)(int, const char *, int, unsigned int, struct statx *);
using StatfsFunc = int (*)(const char *, struct statfs *);
using StatvfsFunc = int (*)(const char *, struct statvfs *);
using PathconfFunc = long (*)(const char *, int);

// ---- 目录枚举 ----
using OpendirFunc = DIR *(*)(const char *);
using ScandirFunc = int (*)(const char *, struct dirent ***,
                            int (*)(const struct dirent *),
                            int (*)(const struct dirent **, const struct dirent **));
using ScandiratFunc = int (*)(int, const char *, struct dirent ***,
                              int (*)(const struct dirent *),
                              int (*)(const struct dirent **, const struct dirent **));

// ---- 链接 ----
using LinkFunc = int (*)(const char *, const char *);
using LinkatFunc = int (*)(int, const char *, int, const char *, int);
using SymlinkFunc = int (*)(const char *, const char *);
using SymlinkatFunc = int (*)(const char *, int, const char *);
using ReadlinkFunc = ssize_t (*)(const char *, char *, size_t);
using ReadlinkatFunc = ssize_t (*)(int, const char *, char *, size_t);
using ReadlinkChkFunc = ssize_t (*)(const char *, char *, size_t, size_t);
using ReadlinkatChkFunc = ssize_t (*)(int, const char *, char *, size_t, size_t);

// ---- 属主/时间戳/截断 ----
using ChownFunc = int (*)(const char *, uid_t, gid_t);
using LchownFunc = int (*)(const char *, uid_t, gid_t);
using FchownatFunc = int (*)(int, const char *, uid_t, gid_t, int);
using UtimeFunc = int (*)(const char *, const struct utimbuf *);
using UtimesFunc = int (*)(const char *, const struct timeval[2]);
using LutimesFunc = int (*)(const char *, const struct timeval[2]);
using FutimesatFunc = int (*)(int, const char *, const struct timeval[2]);
using UtimensatFunc = int (*)(int, const char *, const struct timespec[2], int);
using TruncateFunc = int (*)(const char *, off64_t);

// ---- 删除/重命名/目录/特殊文件 ----
using UnlinkFunc = int (*)(const char *);
using UnlinkatFunc = int (*)(int, const char *, int);
using RemoveFunc = int (*)(const char *);
using RenameFunc = int (*)(const char *, const char *);
using RenameatFunc = int (*)(int, const char *, int, const char *);
using Renameat2Func = int (*)(int, const char *, int, const char *, unsigned int);
using MkdirFunc = int (*)(const char *, mode_t);
using MkdiratFunc = int (*)(int, const char *, mode_t);
using RmdirFunc = int (*)(const char *);
using MknodFunc = int (*)(const char *, mode_t, dev_t);
using MknodatFunc = int (*)(int, const char *, mode_t, dev_t);
using MkfifoFunc = int (*)(const char *, mode_t);
using MkfifoatFunc = int (*)(int, const char *, mode_t);

// ---- 权限/路径解析 ----
using ChmodFunc = int (*)(const char *, mode_t);
using FchmodFunc = int (*)(int, mode_t);
using FchmodatFunc = int (*)(int, const char *, mode_t, int);
using RealpathFunc = char *(*)(const char *, char *);

// ---- 工作目录 ----
using ChdirFunc = int (*)(const char *);
using GetcwdFunc = char *(*)(char *, size_t);
using GetcwdChkFunc = char *(*)(char *, size_t, size_t);

// ---- 扩展属性/监听 ----
using GetxattrFunc = ssize_t (*)(const char *, const char *, void *, size_t);
using SetxattrFunc = ssize_t (*)(const char *, const char *, const void *, size_t, int);
using ListxattrFunc = ssize_t (*)(const char *, char *, size_t);
using RemovexattrFunc = int (*)(const char *, const char *);
using InotifyAddWatchFunc = int (*)(int, const char *, uint32_t);

// ---- 进程加载 ----
using ExecveFunc = int (*)(const char *, char *const[], char *const[]);

}  // namespace box::io

#endif  // BOX_IO_IO_TYPES_H
