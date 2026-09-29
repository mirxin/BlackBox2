#ifndef BOX_IO_IO_TYPES_H
#define BOX_IO_IO_TYPES_H

#include <stdio.h>
#include <sys/stat.h>
#include <sys/types.h>

// libc 中被 hook 的原始函数类型。
// 注意：32/64 位修饰符（open64/stat64 等）在 arm64 上只是别名，重复 Hook
// 同一个地址会失败，因此这里只保留基础符号。
namespace box::io {

using OpenFunc = int (*)(const char *, int, ...);
using OpenAtFunc = int (*)(int, const char *, int, ...);
using FopenFunc = FILE *(*)(const char *, const char *);

using AccessFunc = int (*)(const char *, int);
using FaccessatFunc = int (*)(int, const char *, int, int);
using StatFunc = int (*)(const char *, struct stat *);
using LstatFunc = int (*)(const char *, struct stat *);
using FstatatFunc = int (*)(int, const char *, struct stat *, int);

using UnlinkFunc = int (*)(const char *);
using UnlinkatFunc = int (*)(int, const char *, int);
using RemoveFunc = int (*)(const char *);
using RenameFunc = int (*)(const char *, const char *);
using RenameatFunc = int (*)(int, const char *, int, const char *);
using MkdirFunc = int (*)(const char *, mode_t);
using MkdiratFunc = int (*)(int, const char *, mode_t);
using RmdirFunc = int (*)(const char *);

using ChmodFunc = int (*)(const char *, mode_t);
using FchmodFunc = int (*)(int, mode_t);
using FchmodatFunc = int (*)(int, const char *, mode_t, int);
using RealpathFunc = char *(*)(const char *, char *);

}  // namespace box::io

#endif  // BOX_IO_IO_TYPES_H
