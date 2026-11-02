#ifndef BOX_IO_PATH_TRACE_H
#define BOX_IO_PATH_TRACE_H

// 映射轨迹：默认关闭，只在排查重定向问题时打开
// （guest 进程里设 BOX_IO_PATH_TRACE=1，日志写到 <internal_prefix>/path_trace.log）。
namespace box::io {

void set_path_trace_enabled(bool enabled);

// 记录一次映射决策。to 为 nullptr 表示未命中映射（保持原路径）。
// 关闭时只做一次原子读，可以直接放在 hook 热路径上。
void trace_path_map(const char *op, const char *from, const char *to);

}  // namespace box::io

#endif  // BOX_IO_PATH_TRACE_H
