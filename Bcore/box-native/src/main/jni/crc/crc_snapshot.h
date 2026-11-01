#ifndef BOX_CRC_SNAPSHOT_H
#define BOX_CRC_SNAPSHOT_H

#include <stddef.h>

// “磁盘 -> 活内存”方向的镜像文件。
//
// 检测方如果不用 /proc/<pid>/mem，而是用 raw svc 把磁盘上的 libc.so 读出来，
// 再与自己地址空间里的字节比 CRC，crc_memread 那套“替换读到的内存”就失效了。
// 这里反过来：为每个被索引的模块生成一个“内容等于当前活内存”的文件，让检测方
// 读磁盘时读到它。
//
// 文件内容 = 磁盘文件原样 + 所有只读 PT_LOAD 区间用当前进程内存覆盖。
// 可写段（.got/.data/.bss）保持磁盘内容：那部分运行期本来就和磁盘不同，检测方
// 对它的比较只会被标记为“重定位差异”，不影响结论；写进去反而可能让检测方
// 解析出与自身映射不一致的 GOT。
namespace box::crc {

// 为第 module_index 个已索引模块生成/刷新镜像文件，返回一个“稳定”的路径：
// 同一模块在整个进程生命周期内返回同一个指针与同一段字符串，可以直接把它
// 交给任意线程在任意时刻打开。
//
// 内容按当前内存重建，以包含安装得比 crc 更晚的 hook 补丁；重建失败时保留
// 上一份内容（返回依然有效）。返回 nullptr 表示该模块无法建立镜像（memfd 与
// 临时文件都失败），调用方应放弃重定向。
//
// 重建有节流：同一模块在 kMinRefreshIntervalNs（见 .cpp）内只重建一次。检测方
// 常在循环里连续 open 同一模块几十次，每次都整份重写（libart 有几十 MB）会让
// 命中路径退化成一串全量拷贝；而“之后又装了新 hook”是毫秒级偶然事件，不需要
// 每次 open 都覆盖一遍。窗口内的调用直接拿上次的路径，且不取全局锁。
const char *refresh_image_file(size_t module_index);

// 预创建所有模块的镜像容器（固定 fd / 固定路径 + 文件大小），不填内容：
// 第一次真正命中时才按当时内存生成，避免为没人读的模块白复制几十 MB。
// 返回成功的模块数量。失败只记日志：真正的重定向逻辑在首次命中时会再试一次。
size_t prepare_image_files();

// 已经成功建立镜像容器的模块数量。
size_t ready_image_file_count();

// 把 /proc/self/fd/N 反查到的路径映射回模块下标。
//
// 镜像文件名里编码了模块下标（.art_cache_<pid>_<idx>.bin），所以调用方即使完全
// 绕过 gate（自己内联 svc、fd 也没被跟踪），也能凭这个路径认出“这是我生成的
// 镜像”，从而给出与真实模块文件一致的 stat。返回 SIZE_MAX 表示不是镜像文件。
size_t module_index_for_image_path(const char *path);

}  // namespace box::crc

#endif  // BOX_CRC_SNAPSHOT_H
