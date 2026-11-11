#ifndef BOX_CONFIG_FRAMEWORK_CONFIG_H
#define BOX_CONFIG_FRAMEWORK_CONFIG_H

#include <cstddef>
#include <string>
#include <vector>

// 框架自有 native 制品的**唯一名单表**（隐藏 / 解包 / 自识别）。
//
// 背景：这些名单以前散落在四处硬编码 —— `hook/self_libraries.h` 的 kSelfLibraries、
// `hide/hide_init.cpp` 的 kHiddenLibraries、`io/exec_shim.cpp` 的 kShimLibraries、
// 以及 Java 侧 `LinkManager.DEFAULT_HIDDEN_LIBRARIES`，另外还有三份重复的
// 「框架自有目录」与一个写死的 `libvat_native.so`。任何一处漏改都会造成两类事故：
//
//   * 漏在 self 名单里 → PLT 后端给自己的库打 GOT 补丁（等于自己调自己）、
//     syscall 扫描把注入库当成访客 so 去插桩（插桩后自己崩）。
//   * 漏在 hidden 名单里 → `/proc/self/maps` 与 `dl_iterate_phdr` 里留下注入痕迹。
//
// 现在权威名单只有一份，放在宿主 `:black` 的 Link Service（Java 侧 `LinkManager`），
// 在子进程注册时随注册回包下发（见 docs/link.md）。本文件是运行期的存放点：
//
//   * service 还没下发时用下面的**编译期兜底表**（它是 Java 那份的子集，只保证
//     「不把框架自己打坏」，不承诺一劳永逸）；
//   * 下发生效后，所有读者只看发布出去的不可变快照（`Snapshot`）。
//
// 读者全部在热路径上（maps 行过滤器、`dl_iterate_phdr` 回调、GOT 补丁过滤、svc 扫描、
// exec 解包），因此这里的查询**必须无锁、无分配、无系统调用**：发布用「整份填好再
// 换指针」的不可变快照，读者只做一次 acquire 读。
//
// 为什么发布出来的旧快照不释放：本库会被 LD_PRELOAD 进访客进程，`vfork` 出来的子
// 进程可能仍在读旧快照；释放了就是跨 fork 的 use-after-free。发布本身极少发生
// （注册一次 + 宿主侧人工下发），泄漏几份几十 KB 的快照可以忽略。

namespace box::config {

// 单份名单的硬上限。它们同时是线格式上限（见 link/link_protocol.h），下发侧
// 已经按同样的数值卡过一遍。
constexpr size_t kMaxLibraries = 64;
constexpr size_t kMaxDirectories = 16;
constexpr size_t kMaxLibraryName = 128;
constexpr size_t kMaxDirectoryLength = 512;

// ---------------------------------------------------------------------------
// 编译期兜底表（service 未下发时生效）
// ---------------------------------------------------------------------------

// 框架注入进进程的 native 库（so 全名）。三处「按文件名区分自己和别人」的地方共用：
// PLT 后端的 add_ignore、syscall 的访客 so 判定、hide 的 dl_iterate_phdr 过滤。
inline constexpr const char *kBootstrapSelfLibraries[] = {
    "libvmcore.so",
    "libvmpreload.so",
    "libdobby.so",
    "liblsplant.so",
    "liblzma.so",
    "libbytehook.so",
    "libshadowhook.so",
    "libshadowhook_nothing.so",
};

// 需要从 /proc/self/maps 与 dl_iterate_phdr 视图里藏掉的库（短名：无 lib 前缀、无 .so）。
inline constexpr const char *kBootstrapHiddenLibraries[] = {
    "bytehook", "vmcore", "vmpreload", "lzma",
    "dobby",    "lsplant", "shadowhook", "shadowhook_nothing",
};

// 需要从 APK 里解包到 <私有目录>/files/.shim 的库（so 全名）。
//
// 三个 hook 库全部列出，不能按当前后端配置裁剪：force_inline 的安装点在纯 PLT 配置下
// 同样会用到 libdobby.so。libbytehook.so 的 DT_NEEDED 里有 libshadowhook.so，两个都
// 必须落盘到同一目录，否则 LD_PRELOAD 解析依赖失败（访客进程 exit 127）。
// libshadowhook_nothing.so 也不是可选的：libshadowhook 在 sh_linker_init() 里按名
// dlopen 它来触发 linker 的 soinfo 布局扫描，拿不到就 init-errno 12、PLT 腿全灭。
inline constexpr const char *kBootstrapShimLibraries[] = {
    "libvmpreload.so",
    "libdobby.so",
    "libbytehook.so",
    "libshadowhook.so",
    "libshadowhook_nothing.so",
    "libc++_shared.so",
};

// 框架自有目录（按子串匹配）。这些目录下的 so 是插件 / 虚拟系统镜像 / 访客 shim，
// 既不该被当成访客 so 插桩，也不该出现在对外视图里。
inline constexpr const char *kBootstrapOwnedDirectories[] = {
    "/virtual/cache/",
    "/virtual/system/",
    "/files/.shim/",
};

// 检测方自己的模块：开启 kHideProbeModule 时整条从 dl_iterate_phdr 里删掉。
inline constexpr const char *kBootstrapProbeModules[] = {
    "libvat_native.so",
};

// ---------------------------------------------------------------------------
// 运行期名单（service 下发）
// ---------------------------------------------------------------------------

// 服务端下发的整份清单。字段语义与上面的编译期表一一对应，元素写法宽容：
// 路径 / `libfoo.so` / `libfoo` / `foo.so` / `foo` 都会被归一。
//
// 五个桶各自有 `has_*` 标志：**没有标志 = 这一桶保持当前值**（下发侧可能只更新其中
// 一部分，例如宿主侧 setHiddenLibraries 只改隐藏名单）。带标志且为空 = 显式清空。
struct LibrarySets {
    bool has_hidden = false;
    bool has_self = false;
    bool has_shim = false;
    bool has_directories = false;
    bool has_probes = false;

    std::vector<std::string> hidden;       // 短名（内部会归一）
    std::vector<std::string> shim;         // so 全名
    std::vector<std::string> self;         // so 全名
    std::vector<std::string> directories;  // 目录前缀（建议以 '/' 结尾）
    std::vector<std::string> probes;       // 模块 basename

    bool empty() const {
        return !has_hidden && !has_self && !has_shim && !has_directories && !has_probes;
    }
};

// 整份替换并发布（只替换带 has_* 标志的桶）。返回生效后的隐藏条目数。
// **不是增量**：调用方必须把该桶的完整清单传进来（Java 侧 LinkManager 就是这么做的）。
size_t publish(const LibrarySets &sets);

// 只替换「隐藏」桶，其余四个桶沿用当前快照（宿主侧 setHiddenLibraries 用）。
size_t publish_hidden(const std::vector<std::string> &hidden);

// 发布完成后的回调（在发布线程上、所有内部锁之外执行）。给 PLT 后端用：新增的
// 自家库需要补一次 bytehook_add_ignore，否则它会被当成访客 so 打补丁。
// 只保留一个监听者；传 nullptr 取消。
using PublishListener = void (*)();
void set_publish_listener(PublishListener listener);

// ---------------------------------------------------------------------------
// 查询（热路径：无锁、无分配）
// ---------------------------------------------------------------------------

// basename 是否是框架自己的库（传全名，如 "libvmpreload.so"）。
bool is_self_library(const char *basename) noexcept;

// 这个路径 / 文件名是否需要从对外视图里隐藏。写法宽容，见 LibrarySets 的注释。
bool is_hidden_library(const char *path_or_name) noexcept;

// 这个路径是否落在框架自有目录下（子串匹配，与历史实现一致）。
bool is_owned_directory(const char *path) noexcept;

// 是否需要整条删除的检测方模块（basename 比较）。
bool is_probe_module(const char *basename) noexcept;

// 是否需要从 APK 解包到 shim 目录（basename 比较）。
bool is_shim_library(const char *basename) noexcept;

// 遍历接口（exec_shim 解包、memory hider 换映射、PLT 补丁忽略名单要用）。
// count 与 at() 之间可能发生一次发布，因此 at() 越界时返回 nullptr，循环里要判。
size_t self_library_count() noexcept;
const char *self_library_at(size_t index) noexcept;
size_t hidden_library_count() noexcept;
const char *hidden_library_at(size_t index) noexcept;
size_t shim_library_count() noexcept;
const char *shim_library_at(size_t index) noexcept;
size_t directory_count() noexcept;
const char *directory_at(size_t index) noexcept;
size_t probe_count() noexcept;
const char *probe_at(size_t index) noexcept;

}  // namespace box::config

#endif  // BOX_CONFIG_FRAMEWORK_CONFIG_H
