#include "hide/hide.h"

#include <dlfcn.h>

#include <string>

#include "log.h"

namespace box {
namespace {

// 本库所在目录，以 '/' 结尾；解析失败返回空串。
std::string own_library_dir() {
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&Hide::preload_init), &info) == 0 ||
        info.dli_fname == nullptr) {
        return {};
    }

    std::string path(info.dli_fname);
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos) {
        return {};
    }
    path.resize(slash + 1);
    return path;
}

}  // namespace

// 原 ClientMain.hideArtMappings / hideNativeLibraryMappings 的 native 实现：
// 早期调用，安装 /proc/self/maps 的 read 过滤（隐藏 inline hook 痕迹）、
// 属性伪造与 dl_iterate_phdr 过滤。幂等，宿主与访客进程都会调用。
void Hide::preload_init() {
    const int map_hooks = install_map_hider();
    if (map_hooks > 0) {
        LOGI("hide preload: installed map hider with %d hooks", map_hooks);
    } else {
        // 0 既代表“已经装过”也代表“装不上”。后者时 maps 里的注入库会一直可见
        // （link 会报 no filter），但内存扫描不受影响 —— 只警告不当作致命错误。
        LOGW("hide preload: map hider unavailable (0 hooks); maps stays unfiltered");
    }

    const int prop_hooks = install_fake_prop_hooks();
    LOGI("hide preload: installed fake property hooks with %d hooks", prop_hooks);

    // dl_iterate_phdr 过滤：外部枚举者（检测方）不应该看到框架自己的模块。
    // 必须排在 syscall 模块的访客 so 扫描之前（hide 优先级更高），且在访客 so
    // 被 dlopen 之前完成安装。
    const std::string directory = own_library_dir();
    install_phdr_hider(directory.c_str());
}

}  // namespace box
