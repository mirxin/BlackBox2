#ifndef BOX_IO_OPEN_FILTER_H
#define BOX_IO_OPEN_FILTER_H

// open 家族的最后一道路径改写：映射之后、下发内核之前替换路径。
// stat/access/chmod 等入口不需要它，所以不放进 redirect。
//
// 用途：crc 模块把对 libc.so / libart.so 的只读打开换成按活内存生成的镜像文件。
namespace box::io {

// path 是映射之后、即将下发给内核的路径；flags 是等价 open 标志。
// 返回 nullptr 表示不改写；非 nullptr 必须在本次调用期间保持有效。
using OpenPathFilter = const char *(*)(const char *path, int flags);

// 注册过滤器，nullptr 取消。任意线程可随时读写。
void set_open_path_filter(OpenPathFilter filter);

// 应用已注册的过滤器，没有注册时原样返回 path。
const char *filter_open_path(const char *path, int flags);

}  // namespace box::io

#endif  // BOX_IO_OPEN_FILTER_H
