#ifndef BOX_HOOK_SELF_LIBRARIES_H
#define BOX_HOOK_SELF_LIBRARIES_H

#include <string.h>

// 框架自己注入到进程里的 native 库（按 basename 比较）。
//
// 这一份表被多处共用，凡是「按文件名区分我们自己的库和别人的库」的地方都应该
// 查这里，避免各处列表不同步：
//   - hook/bytehook/   PLT 后端不给自己打补丁（否则 hook 实现自己也会被绕一圈）；
//   - syscall/         svc 扫描与访客 so 判定（syscall_scan.cpp）；
//   - hide/            dl_iterate_phdr 过滤（phdr_hider.cpp）与内存映射替换
//                      （hide_init.cpp，那里用的是去掉 lib/.so 的短名）。
//
// 新增注入库时改这里，并同步：
//   - io/exec_shim.cpp 的 kShimLibraries（否则访客进程里解包不出这个 .so）；
//   - hide/hide_init.cpp 的 kHiddenLibraries（短名，用于 maps 伪装）。
namespace box::hook {

inline constexpr const char *kSelfLibraries[] = {
    "libvmcore.so",
    "libvmpreload.so",
    "libdobby.so",
    "liblsplant.so",
    "liblzma.so",
    "libbytehook.so",
    "libshadowhook.so",
    "libshadowhook_nothing.so",
};

inline bool is_self_library(const char *basename) noexcept {
    if (basename == nullptr || basename[0] == '\0') {
        return false;
    }
    for (const char *library : kSelfLibraries) {
        if (strcmp(basename, library) == 0) {
            return true;
        }
    }
    return false;
}

}  // namespace box::hook

#endif  // BOX_HOOK_SELF_LIBRARIES_H
