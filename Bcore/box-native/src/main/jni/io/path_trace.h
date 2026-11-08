#ifndef BOX_IO_PATH_TRACE_H
#define BOX_IO_PATH_TRACE_H

// 映射轨迹：默认关闭，只在排查重定向问题时由代码调用 set_path_trace_enabled(true)
// 打开（日志写到 <internal_prefix>/path_trace.log）。不再由环境变量开启。
namespace box::io {

void set_path_trace_enabled(bool enabled);

// 记录一次映射决策。to 为 nullptr 表示未命中映射（保持原路径）。
// 关闭时只做一次原子读，可以直接放在 hook 热路径上。
void trace_path_map(const char *op, const char *from, const char *to);

}  // namespace box::io

#endif  // BOX_IO_PATH_TRACE_H
