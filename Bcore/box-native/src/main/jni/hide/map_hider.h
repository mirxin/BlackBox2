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
