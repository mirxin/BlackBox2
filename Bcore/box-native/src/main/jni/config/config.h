#ifndef BOX_CONFIG_CONFIG_H
#define BOX_CONFIG_CONFIG_H

#include <stddef.h>

#include <string>
#include <vector>

namespace box {

// 框架自有 native 制品的唯一名单表（隐藏 / 解包 / 自识别）。
//
// 这些名单以前散落在四处硬编码，任何一处漏改都会造成两类事故：
//   * 漏在 self 名单里 → PLT 后端给自己的库打 GOT 补丁（自己调自己）、syscall 扫描
//     把注入库当成访客 so 去插桩（插桩后自己崩）。
//   * 漏在 hidden 名单里 → /proc/self/maps 与 dl_iterate_phdr 里留下注入痕迹。
//
// 权威名单在宿主 :black 的 Link Service（Java 侧 LinkEncapsulation），随注册回包下发。
// service 还没下发时用下面的编译期兜底表，只保证「不把框架自己打坏」。
//
// 读者全部在热路径上（maps 行过滤器、dl_iterate_phdr 回调、GOT 补丁过滤、svc 扫描、
// exec 解包），因此查询必须无锁、无分配、无系统调用：发布用「整份填好再换指针」的
// 不可变快照，读者只做一次 acquire 读。
//
// 已发布的旧快照不释放：本库会被 LD_PRELOAD 进访客进程，vfork 出来的子进程可能仍在
// 读旧快照，释放了就是跨 fork 的 use-after-free。发布本身极少发生，泄漏可以忽略。
class Config {
public:
    // 单份名单的硬上限。它们同时是线格式上限（见 link/link_protocol.h）。
    static constexpr size_t kMaxLibraries = 64;
    static constexpr size_t kMaxDirectories = 16;
    static constexpr size_t kMaxLibraryName = 128;
    static constexpr size_t kMaxDirectoryLength = 512;

    // 服务端下发的整份清单。字段语义与编译期表一一对应，元素写法宽容：路径 /
    // libfoo.so / libfoo / foo.so / foo 都会被归一。
    //
    // 四个桶各有 has_* 标志：没有标志 = 这一桶保持当前值（下发侧可能只更新其中一部分）；
    // 带标志且为空 = 显式清空。
    struct LibrarySets {
        bool has_hidden = false;
        bool has_self = false;
        bool has_shim = false;
        bool has_directories = false;

        std::vector<std::string> hidden;       // 短名（内部会归一）
        std::vector<std::string> shim;         // so 全名
        std::vector<std::string> self;         // so 全名
        std::vector<std::string> directories;  // 目录前缀（建议以 '/' 结尾）

        bool empty() const {
            return !has_hidden && !has_self && !has_shim && !has_directories;
        }
    };

    // 整份替换并发布（只替换带 has_* 标志的桶）。返回生效后的隐藏条目数。
    // 不是增量：调用方必须把该桶的完整清单传进来。
    static size_t publish(const LibrarySets &sets);

    // 只替换「隐藏」桶，其余三个桶沿用当前快照。
    static size_t publish_hidden(const std::vector<std::string> &hidden);

    // 发布完成后的回调（在发布线程上、所有内部锁之外执行）。给 PLT 后端用：新增的
    // 自家库需要补一次 bytehook_add_ignore，否则它会被当成访客 so 打补丁。
    // 只保留一个监听者；传 nullptr 取消。
    using PublishListener = void (*)();
    static void set_publish_listener(PublishListener listener);

    // basename 是否是框架自己的库（传全名，如 "libvmpreload.so"）。
    static bool is_self_library(const char *basename) noexcept;

    // 这个路径 / 文件名是否需要从对外视图里隐藏。写法宽容，见 LibrarySets 的注释。
    static bool is_hidden_library(const char *path_or_name) noexcept;

    // 这个路径是否落在框架自有目录下（子串匹配）。
    static bool is_owned_directory(const char *path) noexcept;

    // 是否需要从 APK 解包到 shim 目录（basename 比较）。
    static bool is_shim_library(const char *basename) noexcept;

    // 遍历接口。count 与 at() 之间可能发生一次发布，因此 at() 越界时返回 nullptr。
    static size_t self_library_count() noexcept;
    static const char *self_library_at(size_t index) noexcept;
    static size_t hidden_library_count() noexcept;
    static const char *hidden_library_at(size_t index) noexcept;
    static size_t shim_library_count() noexcept;
    static const char *shim_library_at(size_t index) noexcept;
    static size_t directory_count() noexcept;
    static const char *directory_at(size_t index) noexcept;
};

}  // namespace box

#endif  // BOX_CONFIG_CONFIG_H
