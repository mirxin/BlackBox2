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

// 被 hook 的 libc 函数原型。libc.map.txt 里标 `# arm x86` 的符号（__open/__openat/
// __getcwd）在 arm64 不导出，不要放进安装表。
namespace box::io {

using OpenFunc = int (*)(const char *, int, ...);
using OpenAtFunc = int (*)(int, const char *, int, ...);
using OpenFortifyFunc = int (*)(const char *, int);
using OpenAtFortifyFunc = int (*)(int, const char *, int);
using FopenFunc = FILE *(*)(const char *, const char *);
using FreopenFunc = FILE *(*)(const char *, const char *, FILE *);
using CreatFunc = int (*)(const char *, mode_t);

using AccessFunc = int (*)(const char *, int);
using FaccessatFunc = int (*)(int, const char *, int, int);
using StatFunc = int (*)(const char *, struct stat *);
using LstatFunc = int (*)(const char *, struct stat *);
using FstatatFunc = int (*)(int, const char *, struct stat *, int);
using FstatFunc = int (*)(int, struct stat *);
using StatxFunc = int (*)(int, const char *, int, unsigned int, struct statx *);
using StatfsFunc = int (*)(const char *, struct statfs *);
using StatvfsFunc = int (*)(const char *, struct statvfs *);
using PathconfFunc = long (*)(const char *, int);

using OpendirFunc = DIR *(*)(const char *);
using ScandirFunc = int (*)(const char *, struct dirent ***,
                            int (*)(const struct dirent *),
                            int (*)(const struct dirent **, const struct dirent **));
using ScandiratFunc = int (*)(int, const char *, struct dirent ***,
                              int (*)(const struct dirent *),
                              int (*)(const struct dirent **, const struct dirent **));
// readdir/opendir/scandir 底下都落到这里：前三个只决定「打开哪个目录」，
// 「目录里有哪些条目」只有 getdents64 能管（见 view_filter.h 的 DirentHideFilter）。
using Getdents64Func = ssize_t (*)(int, void *, size_t);

using LinkFunc = int (*)(const char *, const char *);
using LinkatFunc = int (*)(int, const char *, int, const char *, int);
using SymlinkFunc = int (*)(const char *, const char *);
using SymlinkatFunc = int (*)(const char *, int, const char *);
using ReadlinkFunc = ssize_t (*)(const char *, char *, size_t);
using ReadlinkatFunc = ssize_t (*)(int, const char *, char *, size_t);
using ReadlinkChkFunc = ssize_t (*)(const char *, char *, size_t, size_t);
using ReadlinkatChkFunc = ssize_t (*)(int, const char *, char *, size_t, size_t);

using ChownFunc = int (*)(const char *, uid_t, gid_t);
using LchownFunc = int (*)(const char *, uid_t, gid_t);
using FchownatFunc = int (*)(int, const char *, uid_t, gid_t, int);
using UtimeFunc = int (*)(const char *, const struct utimbuf *);
using UtimesFunc = int (*)(const char *, const struct timeval[2]);
using LutimesFunc = int (*)(const char *, const struct timeval[2]);
using FutimesatFunc = int (*)(int, const char *, const struct timeval[2]);
using UtimensatFunc = int (*)(int, const char *, const struct timespec[2], int);
using TruncateFunc = int (*)(const char *, off64_t);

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

using ChmodFunc = int (*)(const char *, mode_t);
using FchmodFunc = int (*)(int, mode_t);
using FchmodatFunc = int (*)(int, const char *, mode_t, int);
using RealpathFunc = char *(*)(const char *, char *);

// 模板在 libc 内部按 O_EXCL 冲突反复重试，必须进 libc 之前就换成真实路径。
using MkstempFunc = int (*)(char *);
using MkostempFunc = int (*)(char *, int);
using MkstempsFunc = int (*)(char *, int);
using MkostempsFunc = int (*)(char *, int, int);
using MkdtempFunc = char *(*)(char *);
using MktempFunc = char *(*)(char *);

using MountFunc = int (*)(const char *, const char *, const char *, unsigned long,
                          const void *);
using UmountFunc = int (*)(const char *);
using Umount2Func = int (*)(const char *, int);
using ChrootFunc = int (*)(const char *);
using AcctFunc = int (*)(const char *);
using SwaponFunc = int (*)(const char *, int);
using SwapoffFunc = int (*)(const char *);
using QuotactlFunc = int (*)(int, const char *, int, char *);

using ChdirFunc = int (*)(const char *);
using GetcwdFunc = char *(*)(char *, size_t);
using GetcwdChkFunc = char *(*)(char *, size_t, size_t);

using GetxattrFunc = ssize_t (*)(const char *, const char *, void *, size_t);
using SetxattrFunc = ssize_t (*)(const char *, const char *, const void *, size_t, int);
using ListxattrFunc = ssize_t (*)(const char *, char *, size_t);
using RemovexattrFunc = int (*)(const char *, const char *);
using InotifyAddWatchFunc = int (*)(int, const char *, uint32_t);

using ExecveFunc = int (*)(const char *, char *const[], char *const[]);

}  // namespace box::io

#endif  // BOX_IO_IO_TYPES_H
