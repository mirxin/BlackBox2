#ifndef BOX_CRC_FILEHOOK_H
#define BOX_CRC_FILEHOOK_H

#include <stddef.h>

// “目标模块文件 -> 活内存镜像”的重定向。
//
// 场景：检测方不读 /proc/<pid>/mem，而是用 raw svc 或 libc 把磁盘上的 libc.so
// 读出来，再用内存里的字节和它逐段比 CRC / 比对函数序言。此时内存读取 hook
// 帮不上忙，必须让“磁盘侧”读到与当前内存一致的内容。
//
// 两条入口都要覆盖：
//   1. raw svc 层：应用 so 里的 openat 指令（检测方常用内联汇编绕过 libc）；
//   2. libc 层：open/openat/open2/openat2/fopen/freopen/creat。
//
// 只处理只读打开，不碰任何写入/创建/截断语义；/proc 下的路径完全不参与
// （maps、map_files 的读取必须保持真实）。
namespace box::crc {

// 判断一次只读打开是否命中目标模块；返回模块下标，SIZE_MAX 表示不命中。
// 供 crc_svcbridge 的 openat2 gate 复用（普通 openat/openat2 的 svc 观察者
// 直接用内部的 match_module）。
//
// dirfd 参与判定：`openat(dirfd, "libc.so", O_RDONLY)` 这类相对路径会先按
// /proc/self/fd/<dirfd> 反查出目录再拼成绝对路径；AT_FDCWD 的相对路径受
// 进程 cwd 影响、意义不大，直接不命中。
size_t find_redirect_module(int dirfd, const char *path, int flags);

// 安装重定向。需要 prepare_images() 已完成（有模块被索引）。幂等。
void install_file_hooks();

bool file_hooks_installed();

// 总开关：BOX_CRC_FILE_REDIRECT=0 关闭。默认开启。
bool file_redirect_enabled();

}  // namespace box::crc

#endif  // BOX_CRC_FILEHOOK_H
