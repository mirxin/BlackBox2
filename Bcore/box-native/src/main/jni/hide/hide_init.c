#include "hide/hide.h"

#include <limits.h>
#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

// 本库所在目录，以 '/' 结尾；解析失败返回空串。
static void own_library_dir(char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return;
    }
    out[0] = '\0';

    // 反查用 xDL 而不是 dladdr：dladdr 只认 .dynsym，而本库是 LD_PRELOAD 进来的
    // 注入库，某些构建下它的符号不在导出表里，dladdr 会返回 0 —— 那样 own_directory
    // 变成空串，own_directory_is_empty() 恒真，hide 的「自有目录」判定就整体失效。
    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (!box_xdl_address_info((void *)(void (*)(void))&box_hide_preload_init, &info) ||
        info.dli_fname == NULL) {
        return;
    }

    // C: 旧实现用 std::string + rfind/resize；C 里直接找最后一个 '/' 并截断。
    const char *path = info.dli_fname;
    const char *slash = strrchr(path, '/');
    if (slash == NULL) {
        return;
    }
    const size_t length = (size_t)(slash - path) + 1;
    if (length >= capacity) {
        return;
    }
    memcpy(out, path, length);
    out[length] = '\0';
}

// 原 ClientCore.hideArtMappings / hideNativeLibraryMappings 的 native 实现：
// 早期调用，安装 /proc/self/maps 的 read 过滤（隐藏 inline hook 痕迹）、
// 属性伪造与 dl_iterate_phdr 过滤。幂等，宿主与访客进程都会调用。
void box_hide_preload_init(void) {
    const int map_hooks = box_hide_install_map_hider();
    if (map_hooks > 0) {
        LOGI("hide preload: installed map hider with %d hooks", map_hooks);
    } else {
        // 0 既代表“已经装过”也代表“装不上”。后者时 maps 里的注入库会一直可见
        // （link 会报 no filter），但内存扫描不受影响 —— 只警告不当作致命错误。
        LOGW("hide preload: map hider unavailable (0 hooks); maps stays unfiltered");
    }

    const int prop_hooks = box_hide_install_fake_prop_hooks();
    LOGI("hide preload: installed fake property hooks with %d hooks", prop_hooks);

    // dl_iterate_phdr 过滤：外部枚举者（检测方）不应该看到框架自己的模块。
    // 必须排在 syscall 模块的访客 so 扫描之前（hide 优先级更高），且在访客 so
    // 被 dlopen 之前完成安装。
    char directory[PATH_MAX];
    own_library_dir(directory, sizeof(directory));
    box_hide_install_phdr_hider(directory);
}
