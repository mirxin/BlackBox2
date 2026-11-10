#include "hide_init.h"

#include <dlfcn.h>

#include <string>

#include "fake_prop.h"
#include "hide_policy.h"
#include "log.h"
#include "map_hider.h"
#include "phdr_hider.h"
#include "memory_hider.h"

// 原 ClientMain.hideArtMappings / hideNativeLibraryMappings 的 native 实现。
//
// 原先由 Java 侧通过 ProcessCore.getContext().getApplicationInfo().nativeLibraryDir
// 拿到 APK 的 native 库目录，再逐个库调用 VMCore.hideModuleMemory。迁移到 native
// 后直接用 dladdr 解析本库所在目录，宿主与访客进程都能得到正确结果：
//   - 宿主：本库是作为 libvmcore.so 依赖载入的 libvmpreload.so；
//   - 访客：本库是被 LD_PRELOAD 注入的 libvmpreload.so；
//   两者都位于 APK 的 nativeLibraryDir。
namespace box::hide
{
    namespace
    {

        // 需要从 /proc/self/maps 中隐藏的注入库（与旧 ClientMain.HIDDEN_LIBRARIES 对齐，
        // 并补上重命名后的 vmpreload）。
        //
        // bytehook / shadowhook 是 libvmpreload.so 的 DT_NEEDED（见 jni/CMakeLists.txt），
        // 一定会被载入；shadowhook_nothing 则是 libshadowhook 初始化时按名 dlopen 的
        // 探测库（见 hook/shadowhook/shadowhook_backend.cpp），同样会进本进程。列在这里
        // 是为了让它们的映射也被伪装。没载入时 replace_module_mappings 找不到对应映射
        // 直接返回 0，不会报错。
        constexpr const char *kHiddenLibraries[] = {
            "bytehook",
            "vmcore",
            "vmpreload",
            "lzma",
            "dobby",
            "lsplant",
            "shadowhook",
            "shadowhook_nothing",
        };

        // 本库所在目录，以 '/' 结尾；解析失败返回空串。
        std::string own_library_dir()
        {
            Dl_info info{};
            if (dladdr(reinterpret_cast<void *>(&preload_init), &info) == 0 ||
                info.dli_fname == nullptr)
            {
                return {};
            }

            std::string path(info.dli_fname);
            const size_t slash = path.rfind('/');
            if (slash == std::string::npos)
            {
                return {};
            }
            path.resize(slash + 1);
            return path;
        }

    } // namespace

    void preload_init()
    {
        // 先读策略：下面每一项是否安装，都由它决定。默认只做“不改内存可见性”的
        // 那几项，详见 hide_policy.h 文件头。
        apply_hide_environment();
        const uint32_t features = hide_features();
        LOGI("hide preload: features 0x%02x (%s)", features,
             hide_features_to_string(features).c_str());

        // maps 视图改写（行过滤 / 合并）是唯一需要 hook libc read 的项。
        // 没有这一项就不装，进程里每一次读文件都会少一层转发。
        if ((features & (kHideMapsFilter | kHideMapsMerge)) != 0)
        {
            const int hooks = install_map_hider();
            if (hooks > 0)
            {
                LOGI("hide preload: installed map hider with %d hooks", hooks);
            }
            else
            {
                // 0 既代表“已经装过”也代表“装不上”。后者时 maps 里的注入库会
                // 一直可见（link 会报 no filter），但内存扫描不受影响 —— 属于
                // 可以接受的降级，所以只警告不当作致命错误。
                LOGW("hide preload: map hider unavailable (0 hooks); maps stays unfiltered");
            }
        }
        else
        {
            LOGI("hide preload: map hider disabled by policy");
        }

        // 属性伪造：hook libc 的属性读取入口，让 guest 读到一台“新设备”。
        if (hide_feature_enabled(kHideFakeProp))
        {
            const int prop_hooks = install_fake_prop_hooks();
            LOGI("hide preload: installed fake property hooks with %d hooks", prop_hooks);
        }

        const std::string directory = own_library_dir();

        // dl_iterate_phdr 过滤：外部枚举者（检测方）不应该看到框架自己的模块。
        // 必须排在 syscall 模块的访客 so 扫描之前（hide 优先级更高），且在访客 so
        // 被 dlopen 之前完成安装。
        //
        // 装它等于 hook 一次 dl_iterate_phdr（force_inline），但只改 dlpi_name，
        // dlpi_addr/dlpi_phdr 原样保留，因此不影响任何工具按地址回溯模块。
        if (hide_feature_enabled(kHideModuleDisguise) ||
            hide_feature_enabled(kHideProbeModule))
        {
            install_phdr_hider(directory.c_str());
        }
        else
        {
            LOGI("hide preload: phdr hider disabled by policy");
        }

        // 把模块的映射换成匿名页。这一项会改变段的后备身份（maps 里的路径消失、
        // 区间变成匿名），对任何按 maps 扫描内存的工具都是破坏性的，且收益很窄，
        // 因此默认关闭；只在 setHideFeatures 显式打开时执行。
        if (!hide_feature_enabled(kHideMemoryReplace))
        {
            LOGI("hide preload: memory replacement disabled by policy");
            return;
        }

        if (directory.empty())
        {
            LOGW("hide preload: unable to resolve own library directory; skip memory hiding");
            return;
        }

        for (const char *name : kHiddenLibraries)
        {
            const std::string library = directory + "lib" + name + ".so";
            const int replaced = replace_module_mappings(library.c_str());
            LOGI("hide preload: replaced %d %s memory mappings for %s", replaced, name,
                 library.c_str());
        }
    }

} // namespace box::hide
