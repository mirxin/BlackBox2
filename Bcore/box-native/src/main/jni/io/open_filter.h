#ifndef BOX_IO_OPEN_FILTER_H
#define BOX_IO_OPEN_FILTER_H

// open 家族的最后一道改写：映射之后、下发内核之前替换路径。唯一注册者是 crc
// （把对 libc.so / libart.so 的只读打开换成内存镜像文件）。
namespace box::io {

// path 是映射后即将下发的路径。返回 nullptr 表示不改写；非 nullptr 需在本调用内有效。
using OpenPathFilter = const char *(*)(const char *path, int flags);

void set_open_path_filter(OpenPathFilter filter);

const char *filter_open_path(const char *path, int flags);

}  // namespace box::io

#endif  // BOX_IO_OPEN_FILTER_H
