#ifndef BOX_IO_REDIRECT_MAP_H
#define BOX_IO_REDIRECT_MAP_H

#include <stddef.h>

#include "redirect.h"

namespace box::io {

// guest 路径 → 真实路径的映射规则（纯函数）。与 PathRedirect.java 一一对应，同步修改。

// 命中写 out 返回 true；未命中返回 false，out 内容不可用。
bool map_guest_path(const char *absolute_path, const RedirectSnapshot &config, char *out,
                    size_t out_size);

// path 是否位于某个虚拟根之下（含根本身）。
bool path_is_virtual_under(const char *path, const RedirectSnapshot &config);

// 把虚拟根下的真实路径还原成 guest 逻辑路径；不在虚拟根下返回 nullptr。
const char *reverse_map_path(const char *path, const RedirectSnapshot &config, char *out,
                             size_t out_size);

}  // namespace box::io

#endif  // BOX_IO_REDIRECT_MAP_H
