#ifndef BOX_CONFIG_CONFIG_H
#define BOX_CONFIG_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#include "common/containers.h"

#ifdef __cplusplus
extern "C" {
#endif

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

// 单份名单的硬上限。它们同时是线格式上限（见 link/link.h）。
#define BOX_CONFIG_MAX_LIBRARIES 64
#define BOX_CONFIG_MAX_DIRECTORIES 16
#define BOX_CONFIG_MAX_LIBRARY_NAME 128
#define BOX_CONFIG_MAX_DIRECTORY_LENGTH 512

// 服务端下发的整份清单。字段语义与编译期表一一对应，元素写法宽容：路径 /
// libfoo.so / libfoo / foo.so / foo 都会被归一。
//
// 四个桶各有 has_* 标志：没有标志 = 这一桶保持当前值（下发侧可能只更新其中一部分）；
// 带标志且为空 = 显式清空。
//
// 存储内联（不在堆上）：hidden 最多 64 条 x 128 字节，directories 最多 16 条 x 512
// 字节。这是线格式的上限，因此一份 LibrarySets 可以直接编码进消息而不需要额外分配。
typedef struct box_config_library_sets {
    bool has_hidden;
    bool has_self;
    bool has_shim;
    bool has_directories;

    // 四份表各自持有堆存储（首次 push 时按其上限一次性分配）。上限即线格式上限，
    // 因此整份 LibrarySets 可以直接编码进消息而不需要额外约束。
    box_name_list_t hidden;       // 短名（内部会归一）
    box_name_list_t shim;         // so 全名
    box_name_list_t self;         // so 全名
    box_name_list_t directories;  // 目录前缀（建议以 '/' 结尾）
} box_config_library_sets_t;

// 清零四份表（不分配。存储按需在 push 时分配）。
void box_config_library_sets_init(box_config_library_sets_t *sets);

// 释放四份表持有的存储。读过 / 发布过的 LibrarySets 用完必须调它。
void box_config_library_sets_free(box_config_library_sets_t *sets);

// 四个标志全为 false 时返回 true（等价于旧的 empty()）。
bool box_config_library_sets_is_empty(const box_config_library_sets_t *sets);

// 整份替换并发布（只替换带 has_* 标志的桶）。返回生效后的隐藏条目数。
// 不是增量：调用方必须把该桶的完整清单传进来。
size_t box_config_publish(const box_config_library_sets_t *sets);

// 只替换「隐藏」桶，其余三个桶沿用当前快照。
size_t box_config_publish_hidden(const box_name_list_t *hidden);

// 发布完成后的回调（在发布线程上、所有内部锁之外执行）。给 PLT 后端用：新增的
// 自家库需要补一次 bytehook_add_ignore，否则它会被当成访客 so 打补丁。
// 只保留一个监听者；传 NULL 取消。
typedef void (*box_config_publish_listener_t)(void);
void box_config_set_publish_listener(box_config_publish_listener_t listener);

// basename 是否是框架自己的库（传全名，如 "libvmpreload.so"）。
bool box_config_is_self_library(const char *basename);
// 这个路径 / 文件名是否需要从对外视图里隐藏。写法宽容，见 LibrarySets 的注释。
bool box_config_is_hidden_library(const char *path_or_name);
// 这个路径是否落在框架自有目录下（子串匹配）。
bool box_config_is_owned_directory(const char *path);
// 是否需要从 APK 解包到 shim 目录（basename 比较）。
bool box_config_is_shim_library(const char *basename);

// 遍历接口。count 与 at() 之间可能发生一次发布，因此 at() 越界时返回 NULL。
size_t box_config_self_library_count(void);
const char *box_config_self_library_at(size_t index);
size_t box_config_hidden_library_count(void);
const char *box_config_hidden_library_at(size_t index);
size_t box_config_shim_library_count(void);
const char *box_config_shim_library_at(size_t index);
size_t box_config_directory_count(void);
const char *box_config_directory_at(size_t index);

#ifdef __cplusplus
}
#endif

#endif  // BOX_CONFIG_CONFIG_H
