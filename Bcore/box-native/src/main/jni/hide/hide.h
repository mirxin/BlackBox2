#ifndef BOX_HIDE_HIDE_H
#define BOX_HIDE_HIDE_H

#include <cstddef>
#include <string>

#include <jni.h>

namespace box {

// 隐藏模块：/proc/self/maps 行过滤、dl_iterate_phdr 伪装、属性与 Build 伪造。
//
// 只做不改变内存可见性的伪装：maps 只删行、不改区间；dl_iterate_phdr 只换
// dlpi_name，不动 dlpi_addr / dlpi_phdr。
class Hide {
public:
    // maps / smaps 行过滤器（nullptr 清空）。
    //   - 返回 false：不处理，行按原样输出；
    //   - 返回 true ：已接管，line 被改写则输出改写后的内容；
    //   - 返回 true 且 line 为空：丢弃该行（smaps 连同其后的明细行一起丢弃）。
    // 在 read 热路径上调用，实现必须无锁、不可阻塞。
    using MapsLineFilter = bool (*)(std::string &line);
    static void set_maps_line_filter(MapsLineFilter filter);

    // 非 maps fd 的 read 完成后的回调（nullptr 取消）。回调发生在数据返回给调用方
    // 之前，可以改写 buf；处于热路径，实现必须无锁、不可阻塞、不可回调 libc read。
    using ReadSink = void (*)(int fd, void *buf, size_t length);
    static void set_read_sink(ReadSink sink);

    // fd 即将被 close 时的回调（在真正 close 之前，nullptr 取消）。
    using FdCloseSink = void (*)(int fd);
    static void set_fd_close_sink(FdCloseSink sink);

    // read / close 的 inline hook 是否已经装上。
    static bool has_map_read_hook();
    static bool has_fd_close_hook();

    // 安装 /proc/self/maps 的 read 改写。返回实际安装的 hook 数量；
    // 0 表示失败或已经安装。重复调用只装一次。
    static int install_map_hider();

    // 自检：对比原始 read 与 hook 之后 read 的 /proc/self/maps，hook 视图里出现的
    // 每一条区间都必须在原始视图里存在 —— 被隐藏的行可以缺席，但不允许凭空多出。
    // 返回 false 表示视图已经不一致。install_map_hider() 装完后会自动跑一次。
    static bool verify_map_view();

    // 安装系统属性伪造 hook（__system_property_get / _read / _read_callback）。
    // 幂等；返回成功安装的 hook 数量，0 表示全部失败。
    static int install_fake_prop_hooks();

    // 覆盖或新增一条伪造属性（原地更新已有项）。name/value 为空或超长时返回 false。
    static bool set_fake_property(const char *name, const char *value);

    // 清空整张伪造表。
    static void clear_fake_properties();

    // 覆写 android.os.Build 的静态字段。必须在 ART 已启动的 Java 进程里调用。
    static bool apply_fake_build(JNIEnv *env);

    // 运行期追加的 dl_iterate_phdr 伪装判定（nullptr 取消）。matcher 收到模块绝对
    // 路径，返回 true 表示也按系统库伪装。热路径调用，必须无锁、不可阻塞。
    using ExtraDisguiseMatcher = bool (*)(const char *path);
    static void set_extra_disguise_matcher(ExtraDisguiseMatcher matcher);

    // hook dl_iterate_phdr，只对“外部枚举者”隐藏 / 伪装框架自己的库。
    // own_directory 由调用方用 dladdr 解析本库得到（以 '/' 结尾），可为空串。
    static int install_phdr_hider(const char *own_directory);
    static bool phdr_hider_installed();

    // preload 阶段入口：安装 map hider、属性伪造、phdr 过滤。幂等。
    static void preload_init();
};

}  // namespace box

#endif  // BOX_HIDE_HIDE_H
