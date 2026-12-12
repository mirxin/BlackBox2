#ifndef BOX_HIDE_HIDE_H
#define BOX_HIDE_HIDE_H

#include <stdbool.h>
#include <stddef.h>

#include <jni.h>

#include "common/containers.h"

#ifdef __cplusplus
extern "C" {
#endif

// 隐藏模块：/proc/self/maps 行过滤、dl_iterate_phdr 伪装、属性与 Build 伪造。
//
// 只做不改变内存可见性的伪装：maps 只删行、不改区间；dl_iterate_phdr 只换
// dlpi_name，不动 dlpi_addr / dlpi_phdr。

// maps / smaps 行过滤器（NULL 清空）。
//   - 返回 false：不处理，行按原样输出；
//   - 返回 true ：已接管，line 被改写则输出改写后的内容；
//   - 返回 true 且 line 为空：丢弃该行（smaps 连同其后的明细行一起丢弃）。
// 在 read 热路径上调用，实现必须无锁、不可阻塞。
//
// C: 行内容用 box_buf_t 承载（可增长、可截断），不再用 std::string 引用。
typedef bool (*box_hide_maps_line_filter_t)(box_buf_t *line);
void box_hide_set_maps_line_filter(box_hide_maps_line_filter_t filter);

// 非 maps fd 的 read 完成后的回调（NULL 取消）。回调发生在数据返回给调用方之前，
// 可以改写 buf；处于热路径，实现必须无锁、不可阻塞、不可回调 libc read。
typedef void (*box_hide_read_sink_t)(int fd, void *buf, size_t length);
void box_hide_set_read_sink(box_hide_read_sink_t sink);

// fd 即将被 close 时的回调（在真正 close 之前，NULL 取消）。
typedef void (*box_hide_fd_close_sink_t)(int fd);
void box_hide_set_fd_close_sink(box_hide_fd_close_sink_t sink);

// read / close 的 inline hook 是否已经装上。
bool box_hide_has_map_read_hook(void);
bool box_hide_has_fd_close_hook(void);

// 安装 /proc/self/maps 的 read 改写。返回实际安装的 hook 数量；0 表示失败或已经
// 安装。重复调用只装一次。
int box_hide_install_map_hider(void);

// 自检：对比原始 read 与 hook 之后 read 的 /proc/self/maps，hook 视图里出现的每
// 一条区间都必须在原始视图里存在 —— 被隐藏的行可以缺席，但不允许凭空多出。
// 返回 false 表示视图已经不一致。box_hide_install_map_hider() 装完后会自动跑一次。
bool box_hide_verify_map_view(void);

// 安装系统属性伪造 hook（__system_property_get / _read / _read_callback）。
// 幂等；返回成功安装的 hook 数量，0 表示全部失败。
int box_hide_install_fake_prop_hooks(void);

// 覆盖或新增一条伪造属性（原地更新已有项）。name/value 为空或超长时返回 false。
bool box_hide_set_fake_property(const char *name, const char *value);

// 清空整张伪造表。
void box_hide_clear_fake_properties(void);

// 覆写 android.os.Build 的静态字段。必须在 ART 已启动的 Java 进程里调用。
bool box_hide_apply_fake_build(JNIEnv *env);

// 运行期追加的 dl_iterate_phdr 伪装判定（NULL 取消）。matcher 收到模块绝对路径，
// 返回 true 表示也按系统库伪装。热路径调用，必须无锁、不可阻塞。
typedef bool (*box_hide_extra_disguise_matcher_t)(const char *path);
void box_hide_set_extra_disguise_matcher(box_hide_extra_disguise_matcher_t matcher);

// hook dl_iterate_phdr，只对“外部枚举者”隐藏 / 伪装框架自己的库。
// own_directory 由调用方用 dladdr 解析本库得到（以 '/' 结尾），可为空串。
int box_hide_install_phdr_hider(const char *own_directory);
bool box_hide_phdr_hider_installed(void);

// preload 阶段入口：安装 map hider、属性伪造、phdr 过滤。幂等。
void box_hide_preload_init(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HIDE_HIDE_H
