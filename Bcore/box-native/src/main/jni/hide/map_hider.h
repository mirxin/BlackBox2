#pragma once

#include <string>

namespace box::hide {

// maps / smaps 的行过滤器。给其它模块（如 crc 影子 libc）一个在行级别改写 / 隐藏
// 映射视图的挂点，避免多个模块重复 inline hook 同一个 read。
//
// 约定：
//   - 返回 false 表示不处理，行按原样进入 map hider 的合并逻辑；
//   - 返回 true 表示已接管：line 被改写则以改写后的内容输出；
//   - 返回 true 且 line 为空表示丢弃该行；对 smaps 会连同其后的明细行一起丢弃，
//     直到下一个 VMA 头。
//
// 过滤器在 read 热路径上被调用，实现必须无锁、不可阻塞。
using MapsLineFilter = bool (*)(std::string &line);

// 注册 / 清空（filter=nullptr）行过滤器。线程安全，可在安装前后任意时刻调用。
void set_maps_line_filter(MapsLineFilter filter);

// 非 maps fd 的 read 完成后的回调（sink=nullptr 取消）。
//
//   - 仅在 read 真正透传给内核时调用，maps/smaps 的转换读取内部不会触发；
//   - 回调发生在数据返回给调用方之前，可以改写 buf；
//   - 处于 read 热路径，实现必须无锁、不可阻塞、不可回调 libc 的 read。
//
// crc 模块用它把 /proc/<pid>/mem 的读取还原成磁盘镜像。
using ReadSink = void (*)(int fd, void *buf, size_t length);
void set_read_sink(ReadSink sink);

// fd 即将被 close 时的回调（在真正 close 之前，sink=nullptr 取消）。
// 缓存过 fd 状态的模块应在这里失效缓存，避免 fd 号复用后判断错误。
using FdCloseSink = void (*)(int fd);
void set_fd_close_sink(FdCloseSink sink);

// read / close 的 inline hook 是否已经装上。其它模块据此决定是复用本模块的
// read hook（注册 sink），还是自己装一份。
bool has_map_read_hook();
bool has_fd_close_hook();

// 通过 inline hook libc 的 read，对 /proc/self/maps（以及 /proc/<pid>/maps、
// /proc/self/task/<tid>/maps）的读取结果做一次“合并”：
// 把同一模块被拆分出来的、地址与文件偏移都连续的相邻 VMA 合并成一行。
//
// 典型场景：libart.so 被 LSPosed inline hook 之后，r-xp 段会碎成很多行：
//
//   773ec00000-773ec40000 r-xp 00200000 ... /apex/.../libart.so
//   773ec40000-773ec41000 r-xp 00240000 ... /apex/.../libart.so
//   773ec41000-773ec47000 r-xp 00241000 ... /apex/.../libart.so
//   ...
//
// 合并后重新变回一整段，看起来和未注入时一致：
//
//   773ec00000-773f3e3000 r-xp 00200000 ... /apex/.../libart.so
//
// 只处理 “maps” 文件，不处理 “smaps”：smaps 每个 VMA 后面跟着 Size/Rss 等
// 明细行，只合并表头会让文件结构损坏，需要连同明细一起合并，另行处理。
//
// 重复调用只安装一次。返回实际安装成功的 hook 数量；0 表示失败或已经安装。
int install_map_hider();

// 运行期开关；关闭后 read 直接透传。默认开启。
void set_map_hider_enabled(bool enabled);

}
