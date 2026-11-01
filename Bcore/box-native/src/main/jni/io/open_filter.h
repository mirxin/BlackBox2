#ifndef BOX_IO_OPEN_FILTER_H
#define BOX_IO_OPEN_FILTER_H

// 打开路径的最后一道改写。
//
// apply_redirect 负责“guest 路径 -> 真实路径”的映射，被 stat/access/xattr/chmod
// 等大量入口共用，不能在里面塞“同一路径换一份内容”的逻辑（否则 stat 一个 so
// 也会被导向镜像文件）。本文件的过滤器只被 open/openat/__open_2/__openat_2/
// fopen/freopen/creat 调用：拿到最终的、即将下发给内核的路径之后，允许注册方
// 换成另一个“内容等价”的文件。
//
// 典型用途：crc 模块把对 libc.so / libart.so 的只读打开重定向到按活内存生成的
// 镜像文件，骗过“读磁盘文件、再与自己地址空间比 CRC”的完整性校验。
namespace box::io {

// path 是 apply_redirect 之后、即将下发给内核的路径；flags 是本次打开的标志
// （fopen/freopen 换算成等价的 open 标志）。
//
// 返回 nullptr 表示不修改；返回非 nullptr 时必须指向本次 open 调用期间都有效的
// 字符串（例如静态缓冲或调用方持有的长期缓冲）。
using OpenPathFilter = const char *(*)(const char *path, int flags);

// 注册过滤器，nullptr 表示取消。任意线程可随时注册/读取。
void set_open_path_filter(OpenPathFilter filter);

// 应用到已注册的过滤器，返回最终路径（没有注册时原样返回 path）。
const char *filter_open_path(const char *path, int flags);

}  // namespace box::io

#endif  // BOX_IO_OPEN_FILTER_H
