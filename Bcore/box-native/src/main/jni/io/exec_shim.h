#ifndef BOX_IO_EXEC_SHIM_H
#define BOX_IO_EXEC_SHIM_H

#include <limits.h>

namespace box::io {

// 访客进程要预加载的 shim：库文件路径与它所在目录。
struct ShimPaths {
    char library[PATH_MAX];
    char directory[PATH_MAX];
};

// 定位 libvmpreload.so，必要时从 APK 解包到应用私有目录；失败时 library 为空。
void resolve_guest_shim(const char *self_path, ShimPaths *out);

// path 是否位于 shim 目录内。该目录是宿主真实路径，不能按虚拟根映射，
// 否则注入的 LD_PRELOAD / LD_LIBRARY_PATH 会指向不存在的虚拟路径。
bool is_shim_directory_path(const char *path, const ShimPaths &shim);

}  // namespace box::io

#endif  // BOX_IO_EXEC_SHIM_H
