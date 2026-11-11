#ifndef BOX_LINK_LINK_HIDDEN_H
#define BOX_LINK_LINK_HIDDEN_H

// 运行期可下发的「框架自有 native 制品名单」。
//
// hide 模块在 preload 阶段已经装好了 /proc/self/maps 的行过滤挂点
// （box::hide::set_maps_line_filter）与 dl_iterate_phdr 过滤。这里把服务进程下发的
// 名单发布进 config/framework_config，再把两个挂点接上 —— 于是不必重编、也不必重启
// 访客进程就能隐藏新库。
//
// 名单的语义与 config/framework_config.h 一致：隐藏表用「短名」（不含 lib 前缀与
// .so 后缀，如 "vmcore"），但为了容错也接受 "libvmcore" 与 "libvmcore.so" 等写法，
// 内部统一归一再比对。

#include <cstddef>
#include <string>
#include <vector>

#include "config/framework_config.h"

namespace box::link
{

    // 覆盖式设置**隐藏名单**（不是追加，避免历次下发累积成不可回收的集合）。
    // 其余四份表（自身 / shim / 自有目录 / 探针模块）保持当前值。
    // 返回实际生效（成功并入 maps 过滤器 + dl_iterate_phdr 视图）的条目数；
    // 返回 0 表示 hide 模块没有装上行过滤器（maps 视图无法隐藏），此时名单仍被
    // 记录下来，供后续重复下发或诊断读取。
    size_t set_hidden_libraries(const std::vector<std::string> &libraries);

    // 覆盖式设置**整份框架配置**（五份表一起，注册回包与 kSockSetLibrarySets 用）。
    // 返回值语义同上（隐藏条目数）。
    size_t set_library_sets(const box::config::LibrarySets &sets);

} // namespace box::link

#endif // BOX_LINK_LINK_HIDDEN_H
