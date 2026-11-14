#ifndef BOX_IO_VIEW_FILTER_H
#define BOX_IO_VIEW_FILTER_H

#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

// 内核对象身份的视图修正，唯一注册者是 crc。crc 把模块的只读 open 换成内容镜像后，
// fd 的内核身份就是镜像文件（st_size 含 slack、st_ino 不同、readlink 得到镜像路径），
// 检测方任取一处对不上就能判定「这个 fd 不是它自称的文件」。
namespace box::io {

// 修正 fstat / fstatat(AT_EMPTY_PATH) / statx(AT_EMPTY_PATH)，返回 true 表示已改写。
// fstat 是全进程最高频调用之一，实现必须廉价。
using FdStatFilter = bool (*)(int fd, struct stat *info);
using FdStatxFilter = bool (*)(int fd, struct statx *info);

// 虚拟身份路径 → 真正代表的文件，nullptr 表示不替换。返回值只需活到本次调用结束。
using PathViewFilter = const char *(*)(const char *path);

// 该目录条目是否应当隐藏。镜像文件总落在某个可写目录里，枚举目录就能看见它。
using DirentHideFilter = bool (*)(const char *name);

void set_fd_stat_filter(FdStatFilter filter);
void set_fd_statx_filter(FdStatxFilter filter);
void set_path_view_filter(PathViewFilter filter);
void set_dirent_hide_filter(DirentHideFilter filter);

bool filter_fd_stat(int fd, struct stat *info);
bool filter_fd_statx(int fd, struct statx *info);
const char *filter_path_view(const char *path);
bool dirent_hidden(const char *name);

// 原地压缩一块 getdents64 结果，返回新长度。返回 0 表示这一批全被隐藏（后面可能还有
// 条目），拿到非零 result 却得到 0 时必须再读一次，不能当 EOF。
// 放在这里而不是 hooks_dir.cpp：crc_svcbridge 的 raw svc 层要用同一套记录布局。
size_t filter_dirent_buffer(void *buffer, size_t length);

// 一批全是隐藏项时最多补读几轮，用尽后返回 0 当 EOF。
constexpr int kDirentFilterRetries = 8;

}  // namespace box::io

#endif  // BOX_IO_VIEW_FILTER_H
