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

// 通过 inline hook libc 的 read，改写对 /proc/self/maps（以及 /proc/<pid>/maps、
// /proc/self/task/<tid>/maps）的读取结果。
//
// 具体做哪几件事由 hide_policy 决定（见 hide_policy.h）：
//   - 行过滤（kHideMapsFilter，默认开）：只删掉行过滤器点名的那些行；
//   - 相邻 VMA 合并（kHideMapsMerge，**默认关**）：把同一模块被拆分出来的、地址与
//     文件偏移都连续的相邻 VMA 合并成一行。
//
// 合并的典型场景：libart.so 被 inline hook 之后，r-xp 段会碎成很多行：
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
// 但它同时改写了分区拓扑，按合并后的区间去读 /proc/pid/mem 会读到调用方从没见过
// 的地址范围 —— 内存扫描器（GameGuardian 等）因此扫不到东西。没有把段打碎的理由
// 时不要开。
//
// 只处理 “maps” 文件，不处理 “smaps”：smaps 每个 VMA 后面跟着 Size/Rss 等
// 明细行，只合并表头会让文件结构损坏，需要连同明细一起合并，另行处理。
//
// 重复调用只安装一次。返回实际安装成功的 hook 数量；0 表示失败或已经安装。
int install_map_hider();

// 自检：对比“原始 read”与“hook 之后 read”拿到的 /proc/self/maps，确认 hook 之后
// 出现的每一条区间都在原始视图里存在 —— 被隐藏的行可以缺席，但**不允许凭空多出**
// 一段。
//
// 行过滤器只删行，正常情况下不可能造出新区间；这条检查主要盯“策略在运行期被改过、
// 某条流里还压着已经推过 end 的合并条目”这类边界，以及将来任何改写 start/end 字段
// 的过滤器。扫描器按伪造区间去读内存会读到从没见过的地址，所以宁可整体关掉。
//
// 应由真正开启改写的一方（link 注册完行过滤器之后）调用一次。返回 false 表示视图
// 已经不一致，调用方应立刻降级。开启 maps-merge 时该检查自动跳过（拓扑本就被
// 有意改写），因此不会被误报。
bool verify_map_view();

// 运行期开关；关闭后 read 不再改写内容。注意不是“立刻透传”：该 fd 上可能还压着
// 已经从内核读走、尚未交给调用方的字节（out/raw），关闭后的头几次 read 会先把它们
// 以原文形态交完再转为纯透传，否则调用方从当前内核偏移继续读就会缺一段。默认开启。
void set_map_hider_enabled(bool enabled);

}
