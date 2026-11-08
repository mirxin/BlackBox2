#ifndef BOX_LINK_LINK_HIDDEN_H
#define BOX_LINK_LINK_HIDDEN_H

// 运行期可下发的「需要隐藏的 so 列表」。
//
// hide 模块在 preload 阶段已经装好了 /proc/self/maps 的行过滤挂点
// （box::hide::set_maps_line_filter）与 dl_iterate_phdr 过滤，但两者的名单是编译期
// 常量（hide_init.cpp 的 kHiddenLibraries）。这里复用同一个挂点，把服务进程推下来
// 的名单追加进去，于是不必改 soak 内置名单、也不必重启访客进程就能隐藏新库。
//
// 名单的语义与 hide/hide_init.cpp 保持一致：元素是「短名」（不含 lib 前缀与 .so
// 后缀，如 "vmcore"），但为了容错也接受 "libvmcore" 与 "libvmcore.so" 三种写法，
// 内部统一归一到短名再比对。

#include <cstddef>
#include <string>
#include <vector>

namespace box::link
{

    // 覆盖式设置隐藏名单（不是追加，避免历次下发累积成不可回收的集合）。
    // 返回实际生效（成功并入 maps 过滤器 + dl_iterate_phdr 视图）的条目数；
    // 返回 0 表示 hide 模块没有装上行过滤器（maps 视图无法隐藏），此时名单仍被
    // 记录下来，供后续重复下发或诊断读取。
    size_t set_hidden_libraries(const std::vector<std::string> &libraries);

} // namespace box::link

#endif // BOX_LINK_LINK_HIDDEN_H
