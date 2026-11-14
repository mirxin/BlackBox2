#ifndef BOX_IO_VIEW_FILTER_H
#define BOX_IO_VIEW_FILTER_H

#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

// 内核对象身份的视图修正，唯一注册者是 crc：只读 open 被换内容镜像后，fd 的 st_size / st_ino / readlink 路径任一处对不上即被判定伪造。
namespace box::io {

using FdStatFilter = bool (*)(int fd, struct stat *info);
using FdStatxFilter = bool (*)(int fd, struct statx *info);

using PathViewFilter = const char *(*)(const char *path);

using DirentHideFilter = bool (*)(const char *name);

void set_fd_stat_filter(FdStatFilter filter);
void set_fd_statx_filter(FdStatxFilter filter);
void set_path_view_filter(PathViewFilter filter);
void set_dirent_hide_filter(DirentHideFilter filter);

bool filter_fd_stat(int fd, struct stat *info);
bool filter_fd_statx(int fd, struct statx *info);
const char *filter_path_view(const char *path);
bool dirent_hidden(const char *name);

// 原地压缩 getdents64 结果并返回新长度。返回 0 = 这批全隐藏，必须再读一次，不能当 EOF。
size_t filter_dirent_buffer(void *buffer, size_t length);

constexpr int kDirentFilterRetries = 8;

}  // namespace box::io

#endif  // BOX_IO_VIEW_FILTER_H
