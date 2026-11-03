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

// 被 hook 的 libc 函数原型。
//
// arm64(LP64) 上 xxx64 变体多是基础符号的别名，同一地址重复 Hook 会失败，
// 由安装器去重。truncate 例外：bionic 用 __RENAME 让调用者引用 truncate64。
// libc.map.txt 里标 `# arm x86` 的符号（__open/__openat/__getcwd）在 arm64
// 不导出，不要放进安装表。
namespace box::io {

// ---- 打开/创建 ----
using OpenFunc = int (*)(const char *, int, ...);
using OpenAtFunc = int (*)(int, const char *, int, ...);
using OpenFortifyFunc = int (*)(const char *, int);
using OpenAtFortifyFunc = int (*)(int, const char *, int);
using FopenFunc = FILE *(*)(const char *, const char *);
using FreopenFunc = FILE *(*)(const char *, const char *, FILE *);
using CreatFunc = int (*)(const char *, mode_t);

// ---- 状态/访问/文件系统信息 ----
using AccessFunc = int (*)(const char *, int);
using FaccessatFunc = int (*)(int, const char *, int, int);
using StatFunc = int (*)(const char *, struct stat *);
using LstatFunc = int (*)(const char *, struct stat *);
using FstatatFunc = int (*)(int, const char *, struct stat *, int);
// 按 fd 查身份。原表里一直没有它：io 的 stat 家族当初只覆盖了"按路径"的入口，
// 而 crc 把 open 换成镜像文件后，fstat(fd) 是最直接的穿透点。
using FstatFunc = int (*)(int, struct stat *);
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

// readdir/opendir/scandir 底下都落到 getdents64。上面三个入口只管"打开哪个
// 目录"，管不到"目录里有哪些条目"：进程里任何一次 readdir 最终都会经过它，
// 所以想从枚举结果里拿掉某些文件只能在这里做（见 io/view_filter.h 的
// DirentHideFilter）。
using Getdents64Func = ssize_t (*)(int, void *, size_t);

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

// ---- 临时文件模板 ----
// mkstemp 家族在 O_EXCL 冲突时会反复重试同一个模板，模板本身必须是虚拟路径，
// 否则重试会落回真实目录。
using MkstempFunc = int (*)(char *);
using MkostempFunc = int (*)(char *, int);
using MkstempsFunc = int (*)(char *, int);
using MkostempsFunc = int (*)(char *, int, int);
using MkdtempFunc = char *(*)(char *);
using MktempFunc = char *(*)(char *);

// ---- 挂载/命名空间/配额 ----
// 这些函数单独接收路径，且失败前不会先经 open/stat，只能自己映射。
using MountFunc = int (*)(const char *, const char *, const char *, unsigned long,
                          const void *);
using UmountFunc = int (*)(const char *);
using Umount2Func = int (*)(const char *, int);
using ChrootFunc = int (*)(const char *);
using AcctFunc = int (*)(const char *);
using SwaponFunc = int (*)(const char *, int);
using SwapoffFunc = int (*)(const char *);
using QuotactlFunc = int (*)(int, const char *, int, char *);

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
