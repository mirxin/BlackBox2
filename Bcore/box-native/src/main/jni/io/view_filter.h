#ifndef BOX_IO_VIEW_FILTER_H
#define BOX_IO_VIEW_FILTER_H

#include <stddef.h>
#include <sys/stat.h>
#include <sys/types.h>

// 内核对象身份的「视图修正」：让上层看到的 fd / 路径身份与它以为打开的文件一致。
//
// 场景（crc 模块）：open() 被重定向到内容镜像，这个 fd 的内核身份就是镜像文件。
// 检测方不读内容也能拆穿：stat(libc.so).st_size 是真实大小，fstat(fd).st_size 多
// 了 slack，readlink(fd) 是 ".../.art_cache_1234_0.bin"。任意一处对不上，“这个 fd
// 不是它自称的文件”就是结论。所以继 open_filter（路径 -> 镜像）之后还需反向修正：
//
//   - 身份：image fd 的 stat 归还真实模块文件的 stat；
//   - 名字：image fd 的 readlink 结果归还真实模块路径；
//   - 路径：直接对镜像路径做 stat 时归还真实模块的 stat（防御性）；
//   - 存在性：镜像容器目录/文件不出现在目录枚举结果里。
namespace box::io {

// 修正 fstat / fstatat(AT_EMPTY_PATH) / statx(AT_EMPTY_PATH) 的结果。
// info 是内核已填好的内容；返回 true 表示过滤器改写了它。
//
// 实现必须廉价：fstat 是全进程最高频的调用之一。约定是先用 info 里已有的字段
// （大小）做 O(模块数) 比较，命中才考虑发系统调用确认。
using FdStatFilter = bool (*)(int fd, struct stat *info);
using FdStatxFilter = bool (*)(int fd, struct statx *info);

// 路径视图：把“虚拟身份路径”映射回它真正代表的文件。
//
// 两处使用：readlink 的结果（镜像 fd 的链接目标）、stat/access 的输入路径（有人
// 直接拿镜像路径查身份）。返回 nullptr 表示不替换。返回值只需存活到本次调用结束
// ——调用方拿到后立刻下发内核，中间不会再调过滤器，所以用线程局部缓冲也安全。
using PathViewFilter = const char *(*)(const char *path);

// 目录项遮蔽：从 getdents64 结果里去掉 name 指向的条目。
//
// 与上面几个修正同源：镜像文件总得落在某个可写目录里，而“递归扫应用目录找可疑
// 文件”是检测方最省事的手段——不需要知道文件名，把 cache 目录枚举一遍就能看到
// .art_cache_<pid>_<idx>.bin。open/stat 重定向帮不上忙，暴露的不是内容而是存在性，
// 只能在枚举这一层拿掉。返回 true 表示该条目不应出现。实现必须廉价。
using DirentHideFilter = bool (*)(const char *name);

void set_fd_stat_filter(FdStatFilter filter);
void set_fd_statx_filter(FdStatxFilter filter);
void set_path_view_filter(PathViewFilter filter);
void set_dirent_hide_filter(DirentHideFilter filter);

// 依次应用已注册的过滤器；返回 true 表示结果已被改写。
bool filter_fd_stat(int fd, struct stat *info);
bool filter_fd_statx(int fd, struct statx *info);

// 返回替换后的路径（nullptr 表示不替换）。
const char *filter_path_view(const char *path);

// 返回 true 表示这个目录项应当被隐藏。
bool dirent_hidden(const char *name);

// 原地压缩一块 getdents64 结果，去掉 dirent_hidden 认领的条目，返回新有效长度。
//
// 返回 0 有两种可能：这一批全被隐藏（后面可能还有条目），或调用方原本就没拿到
// 数据。拿到非零 result 却得到 0 时必须再发一次 getdents64，不能当 EOF 收工，
// 否则“某批恰好全是镜像文件”会把后面的合法目录项一起吞掉。
//
// 放在这里而不是 hooks_dir.cpp：raw svc 层的 gate（crc_svcbridge）也要用同一套
// 记录布局解析内核缓冲，两处必须一致。
size_t filter_dirent_buffer(void *buffer, size_t length);

// 一批条目全被隐藏时最多再补读几轮，用尽后返回 0 当作 EOF：与其在“整个目录全是
// 镜像文件”时无限循环，不如让这轮枚举提前结束。
constexpr int kDirentFilterRetries = 8;

}  // namespace box::io

#endif  // BOX_IO_VIEW_FILTER_H
