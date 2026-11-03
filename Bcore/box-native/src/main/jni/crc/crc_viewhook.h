#ifndef BOX_CRC_VIEWHOOK_H
#define BOX_CRC_VIEWHOOK_H

#include <stddef.h>
#include <stdint.h>
#include <sys/stat.h>

// “fd 身份”修正：让镜像 fd 看起来就是它被重定向之前的那个模块文件。
//
// 为什么要单独一层：crc_filehook 把 open(".../libc.so") 换成了镜像文件，返回值
// 是一个合法 fd，但它指向的是镜像。检测方不需要读内容就能拆穿这件事：
//
//   fstat(fd).st_size   = 模块大小 + kImageSlackBytes（不是 libc 的真实大小）
//   fstat(fd).st_ino    = 镜像的 inode（与 /system/lib64/libc.so 完全不同）
//   readlink("/proc/self/fd/N") = ".../.art_cache_<pid>_<idx>.bin"
//
// 三条里任意一条成立，"这个 fd 不是它自称的文件" 就成立了。内存里的字节伪装得
// 再干净也没用——检测方根本不用读字节。
//
// 所以这里对三个方向做反向修正（io 模块提供过滤器挂点，见 io/view_filter.h）：
//   - fstat / fstatat(AT_EMPTY_PATH) -> 归还真实模块文件的 stat；
//   - statx(AT_EMPTY_PATH)            -> 同上，statx 版本；
//   - readlink / readlinkat           -> 归还真实模块路径。
//
// 判定 fd 是不是镜像走“先廉价后昂贵”两级：先比 st_size 是否等于某个模块的容器
// 大小（O(模块数) 的整数比较，不发系统调用），命中才 readlinkat 反查确认。fstat
// 是进程里最高频的调用之一，不能每次都为它发一次系统调用。
namespace box::crc {

// 安装四个视图过滤器（fstat / statx / readlink / getdents64）。幂等；需要
// prepare_image_files() 之后调用（要求有模块被索引）。
void install_view_filters();

bool view_filters_installed();

// 给第 module_index 个模块做一次“fd 身份”修正：把 *info 替换成真实模块文件的
// stat。返回 true 表示确实改写了。供 crc_svcbridge 的 raw svc gate 复用
// （那条路径上 fstat 已经被改写成 newfstatat(真实路径)，一般用不到，但 gate 里
// 的兜底分支需要一个不依赖 fd 的入口）。
bool stat_from_module(size_t module_index, struct stat *info);

// 把一个“可能是镜像路径”的字符串还原成真实模块路径；返回 nullptr 表示它不是
// 镜像路径。返回的指针指向**线程局部缓冲**，下次在同一个线程上调用就会被覆盖，
// 所以调用方拿到后要立刻用掉（现有两个调用点都是直接下发内核）。
const char *image_view_path(const char *path);

}  // namespace box::crc

#endif  // BOX_CRC_VIEWHOOK_H
