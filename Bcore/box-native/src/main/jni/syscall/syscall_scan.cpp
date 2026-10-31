#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall_scan.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <strings.h>
#include <unistd.h>

#include "../log.h"
#include "BinarySyscallFinder.h"
#include "exec_ranges.h"
#include "maps_util.h"

namespace box::syscall_hook
{

    std::atomic<bool> all_executive_mem_syscall_hook{false};

    namespace
    {

        // mprotect hook 的按需安装回调（由 syscall_hook 在 preload 时登记）。
        std::atomic<ExecMemHookInstaller> g_exec_mem_hook_installer{nullptr};

        // ---------------------------------------------------------------------------
        // visitor 计数
        //
        // findSyscalls / search_memory_syscall 的回调没有 userdata，只能用 thread_local
        // 上下文把计数和真正的 visitor 传进去。
        // ---------------------------------------------------------------------------

        struct ScanContext
        {
            SyscallSiteVisitor visitor = nullptr;
            int count = 0;
            bool aborted = false;
        };

        thread_local ScanContext *g_scan_context = nullptr;

        bool scan_trampoline(const char *source, int syscall_number, void *site)
        {
            ScanContext *context = g_scan_context;
            if (context == nullptr)
            {
                return false;
            }

            ++context->count;

            if (context->visitor == nullptr)
            {
                return true;
            }
            if (context->visitor(source, syscall_number, site))
            {
                return true;
            }

            context->aborted = true;
            return false;
        }

        class ScanScope
        {
        public:
            explicit ScanScope(ScanContext *context) : previous_(g_scan_context)
            {
                g_scan_context = context;
            }

            ~ScanScope()
            {
                g_scan_context = previous_;
            }

            ScanScope(const ScanScope &) = delete;
            ScanScope &operator=(const ScanScope &) = delete;

        private:
            ScanContext *previous_;
        };

        // ---------------------------------------------------------------------------
        // 已扫描文件去重
        //
        // 只有“成功解析出可执行区间”之后才把文件标记为已扫描：库刚 dlopen 返回时
        // 可能还没进 dl_iterate_phdr，此时标记会让这个库永远漏扫。
        // ---------------------------------------------------------------------------

        std::mutex g_scanned_mutex;
        std::unordered_set<std::string> g_scanned_files;

        bool claim_scan_target(const std::string &path)
        {
            std::lock_guard<std::mutex> lock(g_scanned_mutex);
            return g_scanned_files.insert(path).second;
        }

        void release_scan_target(const std::string &path)
        {
            std::lock_guard<std::mutex> lock(g_scanned_mutex);
            g_scanned_files.erase(path);
        }

        // 按“当前可执行区间”扫描一个已加载 SO。
        // found 写入是否成功解析出可执行区间（决定调用方要不要把文件标记为已扫描）。
        int scan_library_exec_ranges(const std::string &path, SyscallSiteVisitor visitor,
                                     bool *found)
        {
            if (found != nullptr)
            {
                *found = false;
            }
            if (visitor == nullptr)
            {
                return 0;
            }

            std::vector<ExecRange> ranges;
            if (!collect_loaded_library_ranges(path, &ranges))
            {
                return 0;
            }

            if (found != nullptr)
            {
                *found = true;
            }

            int total = 0;
            bool aborted = false;

            for (const ExecRange &range : ranges)
            {
                total += scan_memory_range(path.c_str(), range.start, range.end,
                                           visitor, &aborted);
                if (aborted)
                {
                    break;
                }
            }

            return total;
        }

    } // namespace

    // ---------------------------------------------------------------------------
    // 标志
    // ---------------------------------------------------------------------------

    void set_all_executive_mem_syscall_hook(bool enabled)
    {
        all_executive_mem_syscall_hook.store(enabled, std::memory_order_release);
        LOGI("syscall scan: all_executive_mem_syscall_hook=%d", enabled ? 1 : 0);

        // 打开监听时才去安装 mprotect hook：默认配置下进程里根本不存在这个 hook。
        // 安装失败不影响监听标志本身（下次 set(true) 会再试）。
        if (enabled)
        {
            ExecMemHookInstaller installer =
                g_exec_mem_hook_installer.load(std::memory_order_acquire);
            if (installer != nullptr)
            {
                installer();
            }
        }
    }

    void set_exec_mem_hook_installer(ExecMemHookInstaller installer)
    {
        g_exec_mem_hook_installer.store(installer, std::memory_order_release);
    }

    bool is_all_executive_mem_syscall_hook_enabled()
    {
        return all_executive_mem_syscall_hook.load(std::memory_order_acquire);
    }

    void load_all_executive_mem_syscall_hook_from_env()
    {
        const char *value = getenv("BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK");
        if (value == nullptr || value[0] == '\0')
        {
            return;
        }

        const bool enabled = strcmp(value, "1") == 0 ||
                             strcasecmp(value, "true") == 0 ||
                             strcasecmp(value, "on") == 0 ||
                             strcasecmp(value, "yes") == 0;

        set_all_executive_mem_syscall_hook(enabled);
    }

    // ---------------------------------------------------------------------------
    // 区间扫描
    // ---------------------------------------------------------------------------

    int scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                          SyscallSiteVisitor visitor, bool *aborted)
    {
        if (aborted != nullptr)
        {
            *aborted = false;
        }
        if (start >= end || visitor == nullptr)
        {
            return 0;
        }

        // 读不可读页会直接 SIGSEGV，所以扫描前再做一次整段可读校验。
        // maps 打不开时无法确认，按调用方给的信息继续（旧行为）。
        MemoryRangeState state;
        if (query_memory_range(start, end - start, &state) &&
            (!state.fully_mapped || !state.all_readable))
        {
            LOGW("syscall scan: skip unreadable range [%p, %p) from %s",
                 reinterpret_cast<void *>(start), reinterpret_cast<void *>(end),
                 source != nullptr ? source : "?");
            return 0;
        }

        ScanContext context;
        context.visitor = visitor;

        ScanScope scope(&context);
        search_memory_syscall(start, end, source != nullptr ? source : "",
                              scan_trampoline);

        if (aborted != nullptr)
        {
            *aborted = context.aborted;
        }

        return context.count;
    }

    // ---------------------------------------------------------------------------
    // 加载监听
    // ---------------------------------------------------------------------------

    int scan_loaded_library(const char *requested_path, SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr || !is_worth_scanning(requested_path))
        {
            return 0;
        }

        const char *requested_name = basename_of(requested_path);
        if (requested_name == nullptr || requested_name[0] == '\0')
        {
            return 0;
        }

        // dlopen 的入参可能是相对路径 / 软链接，真实映射路径以 maps 为准。
        std::vector<std::string> candidates;

        for_each_maps_entry([&](const MapsEntry &entry)
                            {
        if (entry.path[0] == '\0' || !is_app_so_path(entry.path)) {
            return true;
        }

        std::string mapped_path = strip_deleted_suffix(entry.path);
        const char *mapped_name = basename_of(mapped_path.c_str());
        if (mapped_name == nullptr || strcmp(mapped_name, requested_name) != 0) {
            return true;
        }

        if (std::find(candidates.begin(), candidates.end(), mapped_path) ==
            candidates.end()) {
            candidates.push_back(std::move(mapped_path));
        }

        return true; });

        if (candidates.empty() && requested_path[0] == '/' && is_app_so_path(requested_path))
        {
            candidates.push_back(strip_deleted_suffix(requested_path));
        }

        int scanned = 0;

        for (const std::string &path : candidates)
        {
            if (!claim_scan_target(path))
            {
                LOGD("syscall scan: application SO already scanned: %s", path.c_str());
                continue;
            }

            LOGI("syscall scan: scanning loaded application SO %s", path.c_str());

            bool found = false;
            const int count = scan_library_exec_ranges(path, visitor, &found);

            if (!found)
            {
                // 库还没出现在 dl_iterate_phdr 里 / maps 里还看不到执行映射：
                // 释放去重标记，等下一次 dlopen 同名库时重试。
                LOGD("syscall scan: %s is not ready to scan; will retry on next load",
                     path.c_str());
                release_scan_target(path);
                continue;
            }

            ++scanned;
            LOGI("syscall scan: %s has %d syscall instruction(s)", path.c_str(), count);
        }

        return scanned;
    }

    int scan_main_executable(SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr)
        {
            return 0;
        }

        std::string path;
        std::vector<ExecRange> ranges;
        if (!collect_main_executable_ranges(&path, &ranges))
        {
            return 0;
        }

        LOGI("syscall scan: main executable %s has %zu executable range(s)",
             path.c_str(), ranges.size());

        int total = 0;
        bool aborted = false;

        for (const ExecRange &range : ranges)
        {
            total += scan_memory_range(path.c_str(), range.start, range.end,
                                       visitor, &aborted);
            if (aborted)
            {
                break;
            }
        }

        return total;
    }

    // ---------------------------------------------------------------------------
    // 进程类型判定 / Virtual Android Application 记录
    // ---------------------------------------------------------------------------

    bool is_android_java_process()
    {
        bool found = false;

        for_each_maps_entry([&](const MapsEntry &entry)
                            {
        if (entry.path[0] == '\0') {
            return true;
        }

        if (strstr(entry.path, "/libart.so") != nullptr ||
            strstr(entry.path, "/libandroid_runtime.so") != nullptr) {
            found = true;
            return false;
        }

        return true; });

        return found;
    }

    void record_virtual_application_libraries()
    {
        std::unordered_set<std::string> libraries;

        for_each_maps_entry([&](const MapsEntry &entry)
                            {
        if (entry.path[0] != '\0' && is_app_so_path(entry.path)) {
            libraries.insert(strip_deleted_suffix(entry.path));
        }
        return true; });

        LOGI("syscall scan: virtual android application has %zu loaded application SO(s) recorded; "
             "scanning them at preload is not implemented",
             libraries.size());

        for (const std::string &path : libraries)
        {
            // 顺便统计每个 SO 当前的可执行区间数，便于排查；
            // 真正预扫描时应按这些区间调用 scan_memory_range，而不是扫整文件。
            std::vector<ExecRange> ranges;
            collect_exec_maps_ranges(path, &ranges);
            LOGI("syscall scan: recorded application SO %s (%zu exec range(s))",
                 path.c_str(), ranges.size());
        }
    }

} // namespace box::syscall

extern "C" void box_vm_set_all_executive_mem_syscall_hook(bool enabled)
{
    box::syscall_hook::set_all_executive_mem_syscall_hook(enabled);
}

extern "C" int box_vm_is_all_executive_mem_syscall_hook_enabled(void)
{
    return box::syscall_hook::is_all_executive_mem_syscall_hook_enabled() ? 1 : 0;
}
