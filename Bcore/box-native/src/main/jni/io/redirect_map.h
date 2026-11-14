#ifndef BOX_IO_REDIRECT_MAP_H
#define BOX_IO_REDIRECT_MAP_H

#include <stddef.h>

#include "redirect.h"

namespace box::io {

// guest → 真实路径映射（纯函数）。与 PathRedirect.java 一一对应，必须同步修改。

bool map_guest_path(const char *absolute_path, const RedirectSnapshot &config, char *out,
                    size_t out_size);

bool path_is_virtual_under(const char *path, const RedirectSnapshot &config);

const char *reverse_map_path(const char *path, const RedirectSnapshot &config, char *out,
                             size_t out_size);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_MAP_H
