#ifndef BOX_HOOK_SELF_LIBRARIES_H
#define BOX_HOOK_SELF_LIBRARIES_H

#include "config/framework_config.h"

namespace box::hook {

// 框架自己注入的 native 库（按 basename）。名单由宿主 LinkEncapsulation 下发，
// 落在 config/framework_config 的运行期快照里。
inline bool is_self_library(const char *basename) noexcept {
    return box::config::is_self_library(basename);
}

}  // namespace box::hook

#endif  // BOX_HOOK_SELF_LIBRARIES_H
