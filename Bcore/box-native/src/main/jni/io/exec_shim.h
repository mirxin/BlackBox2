#ifndef BOX_IO_EXEC_SHIM_H
#define BOX_IO_EXEC_SHIM_H

#include <limits.h>

namespace box::io {

struct ShimPaths {
    char library[PATH_MAX];
    char directory[PATH_MAX];
};

void resolve_guest_shim(const char *self_path, ShimPaths *out);

// path 是否在 shim 目录内。该目录是宿主真实路径，不能按虚拟根映射。
bool is_shim_directory_path(const char *path, const ShimPaths &shim);

}  // namespace box::io

#endif  // BOX_IO_EXEC_SHIM_H
