#include "hide_init.h"

#include <dlfcn.h>

#include <string>

#include "fake_prop.h"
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
        // 一定会被载入；列在这里是为了让它们的映射也被伪装。没载入时
        // replace_module_mappings 找不到对应映射直接返回 0，不会报错。
        constexpr const char *kHiddenLibraries[] = {
            "vmcore",
            "vmpreload",
            "lzma",
            "dobby",
            "lsplant",
            "bytehook",
            "shadowhook",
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
        // 先装 maps 过滤：之后的 memory hider 通过 fopen("/proc/self/maps") 读取映射，
        // 因此顺序与旧 ClientMain 保持一致。
        const int hooks = install_map_hider();
        // LOGI("hide preload: installed map hider with %d hooks", hooks);

        // 属性伪造：hook libc 的属性读取入口，让 guest 读到一台“新设备”。
        const int prop_hooks = install_fake_prop_hooks();
        // LOGI("hide preload: installed fake property hooks with %d hooks", prop_hooks);

        const std::string directory = own_library_dir();

        // dl_iterate_phdr 过滤：外部枚举者（检测方）不应该看到框架自己的模块。
        // 必须排在 syscall 模块的访客 so 扫描之前（hide 优先级更高），且在访客 so
        // 被 dlopen 之前完成安装。
        install_phdr_hider(directory.c_str());

        if (directory.empty())
        {
            LOGW("hide preload: unable to resolve own library directory; skip memory hiding");
            return;
        }

        for (const char *name : kHiddenLibraries)
        {
            const std::string library = directory + "lib" + name + ".so";
            const int replaced = replace_module_mappings(library.c_str());
            // LOGI("hide preload: replaced %d %s memory mappings for %s",replaced, name, library.c_str()); //TODO:疑似未生效?
            /*
            )
    11-07 13:21:16.615 23010 23010 I VmCore  : hide preload: replaced 0 vmcore memory mappings for /data/app/~~t-ak48Pa-3hGA3JqTsvAQw==/xin.micro.blackboxa64-9ApGRlgP_k4W5sukrzbs-Q==/base.apk!/lib/arm64-v8a/libvmcore.so
    11-07 13:21:16.634 23010 23010 I VmCore  : hide preload: replaced 0 vmpreload memory mappings for /data/app/~~t-ak48Pa-3hGA3JqTsvAQw==/xin.micro.blackboxa64-9ApGRlgP_k4W5sukrzbs-Q==/base.apk!/lib/arm64-v8a/libvmpreload.so
    11-07 13:21:16.653 23010 23010 I VmCore  : hide preload: replaced 0 lzma memory mappings for /data/app/~~t-ak48Pa-3hGA3JqTsvAQw==/xin.micro.blackboxa64-9ApGRlgP_k4W5sukrzbs-Q==/base.apk!/lib/arm64-v8a/liblzma.so
    11-07 13:21:16.672 23010 23010 I VmCore  : hide preload: replaced 0 dobby memory mappings for /data/app/~~t-ak48Pa-3hGA3JqTsvAQw==/xin.micro.blackboxa64-9ApGRlgP_k4W5sukrzbs-Q==/base.apk!/lib/arm64-v8a/libdobby.so
    11-07 13:21:16.691 23010 23010 I VmCore  : hide preload: replaced 0 lsplant memory mappings for /data/app/~~t-ak48Pa-3hGA3JqTsvAQw==/xin.micro.blackboxa64-9ApGRlgP_k4W5sukrzbs-Q==/base.apk!/lib/arm64-v8a/liblsplant.so
    11-07 13:21:16.710 23010 23010 I VmCore  : hide preload: replaced 0 bytehook memory mappings for /data/app/~~t-ak48Pa-3hGA3JqTsvAQw==/xin.micro.blackboxa64-9ApGRlgP_k4W5sukrzbs-Q==/base.apk!/lib/arm64-v8a/libbytehook.so
    11-07 13:21:16.728 23010 23010 I VmCore  : hide preload: replaced 0 shadowhook memory mappings for /data/app/~~t-ak48Pa-3hGA3JqTsvAQw==/xin.micro.blackboxa64-9ApGRlgP_k4W5sukrzbs-Q==/base.apk!/lib/arm64-v8a/libshadowhook.so

            */
        }
    }

} // namespace box::hide
