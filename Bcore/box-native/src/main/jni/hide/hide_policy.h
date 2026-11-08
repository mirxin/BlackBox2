#ifndef BOX_HIDE_HIDE_POLICY_H
#define BOX_HIDE_HIDE_POLICY_H

#include <cstddef>
#include <cstdint>
#include <string>

// hide 模块的策略层：把“隐藏”拆成一组互相独立、可以单独开关的能力，默认只开
// 那些**不改变内存可见性**的项。
//
// 背景：hide 装的是 libc 的 `read` hook，进程里所有读文件/读 /proc 的代码都会经过
// 它 —— 包括内存扫描器（GameGuardian、CE、各种 mod 工具）。一旦它把 /proc/<pid>/maps
// 的文本改写过头，扫描器看到的“分区拓扑”就和真实映射对不上：
//
//   - 相邻 VMA 合并直接改写区间的数量与边界：调用方按合并后的 [start,end) 去读
//     /proc/pid/mem，读到的是自己从没见过的地址范围，表现就是“扫不到某类内存”
//     或者扫出来的东西对不上；
//   - 内存映射替换（memory_hider）把文件后备段换成匿名页，映射的“身份”变了，
//     maps 里的路径消失、区间凭空多出来；
//   - 整条删除检测器模块（phdr 的 libvat_native.so）则是直接删数据，任何枚举模块的
//     工具都会缺一块。
//
// 这三项的反检测收益都很窄（只针对个别检测器），破坏面却是所有工具共用的 maps
// 视图，因此默认关闭，需要时用 BOX_HIDE_* 环境变量或 JNI setHideFeatures 显式打开。
//
// 默认（kDefaultHideFeatures）只做无损的视图伪装：
//   - maps 行过滤：只删「本框架注入的 so」那几行，匿名区间一条都不碰；
//   - dl_iterate_phdr 改名：只换 dlpi_name，dlpi_addr/dlpi_phdr 原样；
//   - 属性 / Build 伪造：与内存视图无关。
namespace box::hide {

// 各能力对应的位。日志与解析器都用这组名字，不要在别处另起一套。
constexpr uint32_t kHideMapsFilter = 1u << 0;         // maps 行过滤器（link 的名单）
constexpr uint32_t kHideMapsMerge = 1u << 1;          // 相邻 VMA 合并（改写拓扑）
constexpr uint32_t kHideMapsCrossProcess = 1u << 2;   // 允许改写别的进程的 /proc/<pid>/maps
constexpr uint32_t kHideMemoryReplace = 1u << 3;      // memory_hider：文件段换匿名页
constexpr uint32_t kHideProbeModule = 1u << 4;        // phdr：整条跳过 libvat_native.so
constexpr uint32_t kHideModuleDisguise = 1u << 5;     // phdr：dlpi_name 换 /apex 路径
constexpr uint32_t kHideFakeProp = 1u << 6;           // __system_property_* 伪造
constexpr uint32_t kHideFakeBuild = 1u << 7;          // android.os.Build 静态字段覆写

constexpr uint32_t kHideAllFeatures =
    kHideMapsFilter | kHideMapsMerge | kHideMapsCrossProcess | kHideMemoryReplace |
    kHideProbeModule | kHideModuleDisguise | kHideFakeProp | kHideFakeBuild;

// 只留行过滤：连 dl_iterate_phdr 的改名都不做，用于排查“是不是改名把某个检测器
// 的模块枚举逻辑搞崩了”。
constexpr uint32_t kMinimalHideFeatures = kHideMapsFilter;

// 默认策略。见文件头：合并 / 换映射 / 删模块三项都关。
//
// 跨进程（kHideMapsCrossProcess）也默认关：进程里读 **别的** 进程的 maps 的，几乎
// 全是内存扫描器（GameGuardian、CE、反作弊探针）。它们拿到的是被合并/被删过行的
// 视图，按 [start,end) 去读 /proc/pid/mem 就会踩空 —— 这正是“hide 一开就扫不到 A
// 内存”的直接原因。本框架的隐蔽性靠“自己进程里的视图”，不需要动别人的。
constexpr uint32_t kDefaultHideFeatures =
    kHideMapsFilter | kHideModuleDisguise | kHideFakeProp | kHideFakeBuild;

// 读环境变量并落到运行期开关。幂等；应在任何 hide 子模块安装前调用一次。
//
//   BOX_HIDE_PROFILE   none | minimal | default | full
//   BOX_HIDE_FEATURES  完整替换，逗号/空格/加号分隔；纯十进制视为位掩码
//   BOX_HIDE_OFF       在已有基础上关掉列出的项（也接受 all / none / default / full）
//   BOX_HIDE_ON        在已有基础上打开列出的项
//
// 例：BOX_HIDE_PROFILE=full 恢复 0.8.21 之前的全部行为；
//     BOX_HIDE_PROFILE=none 彻底关掉 hide（排查“到底是不是 hide 干的”时用）；
//     BOX_HIDE_OFF=merge,memreplace,probe 只关掉三项高风险能力。
void apply_hide_environment();

uint32_t hide_features();
void set_hide_features(uint32_t features);
bool hide_feature_enabled(uint32_t feature);

// 解析一段 spec（名字列表或十进制掩码），以 base 为起点做增量，结果写 out。
// 返回 false 表示这段 spec 里没有任何可识别的项，调用方应保持原值。
bool parse_hide_features(const char *spec, uint32_t base, uint32_t *out);

// 把当前策略渲染成十进制，写进 buffer（含结尾 0）。返回写入长度；缓冲区不足返回 0。
// 用途：io 模块把它作为 BOX_HIDE_FEATURES 下发给访客进程，让策略沿 exec 链继承。
size_t hide_environment_spec(char *buffer, size_t size);

// 人类可读的名字列表，日志用（如 "maps-filter,module-disguise,fake-prop"）。
std::string hide_features_to_string(uint32_t features);

// 单个位的规范名；不是单个位时返回 "none"。
const char *hide_feature_name(uint32_t feature);

}  // namespace box::hide

#endif  // BOX_HIDE_HIDE_POLICY_H
