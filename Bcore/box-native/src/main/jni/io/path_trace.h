#ifndef BOX_IO_PATH_TRACE_H
#define BOX_IO_PATH_TRACE_H

// 映射轨迹：默认关闭，排查时调 set_path_trace_enabled(true)，日志写 <internal_prefix>/path_trace.log。
namespace box::io {

void set_path_trace_enabled(bool enabled);

// to 为 nullptr 表示未命中。关闭时只做一次原子读，可放在热路径上。
void trace_path_map(const char *op, const char *from, const char *to);

}  // namespace box::io

#endif  // BOX_IO_PATH_TRACE_H
