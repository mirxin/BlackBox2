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
// 文件内容 = 磁盘文件原样 + 所有 PT_LOAD 区间用当前进程内存覆盖。
// 可写段（.got/.data）也要覆盖：检测方从镜像里读 GOT 时如果拿到磁盘上的旧值，
// 会看到一堆“指向未映射地址”的指针，那本身就是可疑信号；写活内存才对得上它
// 自己映射里的值。仍按 p_filesz 截断，.bss 尾部在文件里本来就不存在。
namespace box::crc {

// 镜像容器比真实模块文件多出的字节数：容器大小 = 模块真实大小 + 这个松量。
//
// 松量的用途不只是“别让大小正好相等”，也让外部（fd 视图过滤器、svc gate）可以用
// 一次整数比较就否掉绝大多数 fd：只有大小恰好等于“某模块大小 + 松量”的 fd 才值得
// 进一步 readlink 确认。两边必须用同一个常量，否则初筛会永远不命中。
constexpr size_t kImageSlackBytes = 4096;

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

// 第 module_index 个模块的镜像容器是否已经就绪（只表示容器建好了，不代表内容
// 填过）。
//
// 这个判据决定了内存侧要不要伪装，见 crc_image.cpp 里 sanitize_memory 的说明：
// 两个方向的伪装必须讲同一个故事，否则检测方各读一次再比对就能发现矛盾。
bool image_container_active(size_t module_index);

// 立刻为第 module_index 个模块建好镜像容器（只建容器，不填内容）。
//
// 运行期追加的模块（crc_svcbridge 插桩过的应用 so）必须走这一步：容器一旦就绪，
// 这个模块的磁盘读取就一定被导向镜像，内存侧也就不再伪装；反过来说，容器还没
// 就绪时内存侧仍在伪装，两边讲的不是同一个故事。所以在把这个模块登记进索引之后、
// 检测方可能来读之前，先把容器落实。
bool ensure_image_container(size_t module_index);

// 把 /proc/self/fd/N 反查到的路径映射回模块下标。
//
// 镜像文件名里编码了模块下标（.art_cache_<pid>_<idx>.bin），所以调用方即使完全
// 绕过 gate（自己内联 svc、fd 也没被跟踪），也能凭这个路径认出“这是我生成的
// 镜像”，从而给出与真实模块文件一致的 stat。返回 SIZE_MAX 表示不是镜像文件。
size_t module_index_for_image_path(const char *path);

}  // namespace box::crc

#endif  // BOX_CRC_SNAPSHOT_H
