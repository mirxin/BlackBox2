#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <sys/syscall.h>

#include <dobby.h>

#include "../log.h"
#include "BinarySyscallFinder.h"
#include "syscall_hook.h"

namespace
{

    std::mutex g_hook_mutex;
    std::mutex g_install_mutex;
    std::mutex g_loader_hook_mutex;

    std::unordered_map<void *, std::string> g_hooked_sites;

    bool g_loader_hooks_installed = false;
    int g_loader_hooks_count = 0;

    using AndroidDlopenExtFunction = void *(*)(const char *, int, const void *);
    AndroidDlopenExtFunction g_original_android_dlopen_ext = nullptr;

    bool is_injected_library(const char *path)
    {
        if (path == nullptr)
            return false;

        const char *name = strrchr(path, '/');
        name = name == nullptr ? path : name + 1;

        static const char *const injected_names[] = {
            "libvmcore.so",
            "libvmpreload.so",
            "libdobby.so",
            "liblzma.so",
            "liblsplant.so"};

        for (const char *injected_name : injected_names)
        {
            if (strcmp(name, injected_name) == 0)
                return true;
        }

        return false;
    }

    bool is_vapp_library(const char *path)
    {
        if (path == nullptr)
            return false;

        static constexpr char kVAppLibraryRoot[] = "/virtual/data/app/";

        const size_t length = strlen(path);
        const bool has_root = strstr(path, kVAppLibraryRoot) != nullptr;
        const bool has_so_suffix = length >= 3 && strcmp(path + length - 3, ".so") == 0;

        return has_root && has_so_suffix && !is_injected_library(path);
    }

    const char *basename_of(const char *path)
    {
        if (path == nullptr)
            return nullptr;

        const char *name = strrchr(path, '/');
        return name == nullptr ? path : name + 1;
    }

    /*
     * DobbyInstrument 回调。
     *
     * 注意：
     *
     * Dobby 的 instrumentation callback 是在被 instrument 的指令
     * 附近进入的，具体寄存器状态必须以 Dobby 当前实现为准。
     *
     * 我们这里不修改任何寄存器，也不修改 syscall。
     *
     * 目标只是观察 x8。
     */
    void on_syscall_instruction(void *address, DobbyRegisterContext *context)
    {
        if (context == nullptr)
        {
            LOGW("syscall instrumentation callback: address=%p context=NULL ",
                 address);
            return;
        }

        const uint64_t x8 = context->general.regs.x8;

        /*
         * 这里暂时只针对第一次 callback 打印完整信息。
         *
         * 如果这个 SVC 被频繁执行，不会产生大量 log。
         */
        LOGI("syscall instrumentation callback: address=%p x8=%llu",
             address, (unsigned long long)x8);

        // if (x8 == (uint64_t)__NR_mprotect)
        // {

        //     LOGW("mprotect syscall callback hit: address=%p x8=%llu",
        //          address, (unsigned long long)x8);
        // }
    }

    bool on_found_raw_syscall(const char *path, int syscall_number, void *instruction)
    {
        if (instruction == nullptr)
            return true;

        /*
         * syscall_number:
         * number = 静态识别为指定syscall
         * -1  = 静态无法识别，需要 runtime 判断 x8
         */
        if (syscall_number != __NR_mprotect && syscall_number != -1)
        {
            return true;
        }

        LOGW("mprotect syscall candidate: %s at %p static_num=%d target=%d",
             path, instruction, syscall_number, __NR_mprotect);

        void *svc_instruction = instruction;

        {
            std::lock_guard<std::mutex> lock(g_hook_mutex);

            if (g_hooked_sites.find(svc_instruction) != g_hooked_sites.end())
            {
                LOGD("syscall site already instrumented: %p", svc_instruction);
                return true;
            }

            g_hooked_sites.emplace(svc_instruction, path != nullptr ? path : "");
        }

        const int result = DobbyInstrument(svc_instruction, on_syscall_instruction);

        if (result != RT_SUCCESS)
        {
            {
                std::lock_guard<std::mutex> lock(g_hook_mutex);
                g_hooked_sites.erase(svc_instruction);
            }

            LOGW("unable to instrument mprotect syscall: %s at %p result=%d",
                 path, svc_instruction, result);

            return true;
        }

        LOGI("instrumented mprotect syscall: %s at %p static_num=%d",
             path, svc_instruction, syscall_number);

        return true;
    }

    int scan_loaded_vapp_library(const char *requested_path)
    {
        if (!is_vapp_library(requested_path))
            return 0;

        LOGI("loader callback received vApp SO %s", requested_path);

        const char *requested_name = basename_of(requested_path);

        if (requested_name == nullptr)
            return 0;

        std::lock_guard<std::mutex> install_lock(g_install_mutex);

        FILE *maps = fopen("/proc/self/maps", "r");

        if (maps == nullptr)
        {
            LOGE("unable to open /proc/self/maps after loading %s", requested_path);
            return 0;
        }

        std::unordered_set<std::string> matched_libraries;

        char line[8192];

        while (fgets(line, sizeof(line), maps) != nullptr)
        {
            unsigned long map_start = 0;
            unsigned long map_end = 0;
            int path_offset = 0;

            /*
             * 这里保持原来的 maps 解析方式。
             *
             * 我们只需要：
             *
             * start
             * end
             * pathname
             */
            if (sscanf(line, "%lx-%lx %*4s %*s %*s %*s %n",
                       &map_start, &map_end, &path_offset) != 2)
            {
                continue;
            }

            if (map_end <= map_start || path_offset <= 0)
            {
                continue;
            }

            char *path = line + path_offset;
            path[strcspn(path, "\r\n")] = '\0';

            if (!is_vapp_library(path))
                continue;

            const char *mapped_name = basename_of(path);

            if (mapped_name != nullptr && strcmp(mapped_name, requested_name) == 0)
            {
                matched_libraries.emplace(path);
            }
        }

        fclose(maps);

        if (matched_libraries.empty())
        {
            LOGW("vApp SO load callback found no matching mapping for %s", requested_path);
            return 0;
        }

        for (const std::string &path : matched_libraries)
        {
            LOGI("scanning newly loaded vApp SO %s", path.c_str());
            findSyscalls(path.c_str(), on_found_raw_syscall);
        }

        LOGI("finished mprotect scan for %s: matched %zu mapped library paths",
             requested_path, matched_libraries.size());

        return static_cast<int>(matched_libraries.size());
    }

    void *hooked_android_dlopen_ext(const char *filename, int flags, const void *extinfo)
    {
        AndroidDlopenExtFunction original;

        {
            std::lock_guard<std::mutex> lock(g_loader_hook_mutex);
            original = g_original_android_dlopen_ext;
        }

        if (original == nullptr)
            return nullptr;

        void *handle = original(filename, flags, extinfo);

        if (handle != nullptr)
        {
            LOGD("android_dlopen_ext loaded %s",
                 filename != nullptr ? filename : "(main program)");

            /*
             * 原来的回退扫描。
             *
             * dlopen 返回之后，library 已经进入 maps。
             */
            if (filename != nullptr)
            {
                scan_loaded_vapp_library(filename);
            }
        }

        return handle;
    }

    bool install_loader_hook(const char *symbol,
                             dobby_dummy_func_t replacement,
                             dobby_dummy_func_t *original,
                             std::unordered_set<void *> &hooked_targets)
    {
        if (symbol == nullptr || replacement == nullptr || original == nullptr)
        {
            return false;
        }

        void *target = dlsym(RTLD_DEFAULT, symbol);

        if (target == nullptr)
        {
            LOGW("unable to find loader symbol %s: %s", symbol, dlerror());
            return false;
        }

        if (!hooked_targets.emplace(target).second)
        {
            LOGW("skip loader hook %s: symbol shares already hooked entry %p",
                 symbol, target);
            return false;
        }

        const int result = DobbyHook(target, replacement, original);

        if (result != RT_SUCCESS || *original == nullptr)
        {
            hooked_targets.erase(target);
            LOGW("unable to hook loader symbol %s at %p result=%d", symbol, target, result);
            return false;
        }

        LOGI("installed loader hook for %s at %p", symbol, target);

        return true;
    }

} // namespace

int install_raw_syscall_hook()
{
    std::lock_guard<std::mutex> lock(g_loader_hook_mutex);

    if (g_loader_hooks_installed)
    {
        LOGI("mprotect syscall load monitor already installed (%d hooks)", g_loader_hooks_count);
        return g_loader_hooks_count;
    }

    std::unordered_set<void *> hooked_targets;

    dobby_dummy_func_t original_android_dlopen_ext = nullptr;

    int installed = 0;

    if (install_loader_hook("android_dlopen_ext",
                            reinterpret_cast<dobby_dummy_func_t>(hooked_android_dlopen_ext),
                            &original_android_dlopen_ext,
                            hooked_targets))
    {
        g_original_android_dlopen_ext =
            reinterpret_cast<AndroidDlopenExtFunction>(original_android_dlopen_ext);

        ++installed;
    }

    g_loader_hooks_count = installed;
    g_loader_hooks_installed = installed > 0;

    LOGI("mprotect syscall load monitor: installed %d loader hooks", installed);

    return installed;
}

namespace box::syscall
{

    void preload_init()
    {
        install_raw_syscall_hook();
    }

} // namespace box::syscall