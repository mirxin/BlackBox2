#ifndef BOX_HOOK_SELF_LIBRARIES_H
#define BOX_HOOK_SELF_LIBRARIES_H

#include "config/framework_config.h"

// 框架自己注入到进程里的 native 库（按 basename 比较）。凡是「按文件名区分我们自己
// 的库和别人的库」的地方都应查这里，避免各处列表不同步：
//   - hook/bytehook/   PLT 后端不给自己打补丁；
//   - syscall/         svc 扫描与访客 so 判定（syscall_scan.cpp）；
//   - hide/            dl_iterate_phdr 过滤（phdr_hider.cpp）。
//
// 名单本身**不再硬编码在这里**：权威来源是宿主 Link Service 的
// `LinkEncapsulation.HIDDEN_LIBRARIES` 一族，注册时随回包下发，落在
// config/framework_config 的运行期快照里；service 未下发时用那里的编译期兜底表。
// 见 config/framework_config.h 与 docs/link.md。
namespace box::hook {

inline bool is_self_library(const char *basename) noexcept {
    return box::config::is_self_library(basename);
}

}  // namespace box::hook

#endif  // BOX_HOOK_SELF_LIBRARIES_H
