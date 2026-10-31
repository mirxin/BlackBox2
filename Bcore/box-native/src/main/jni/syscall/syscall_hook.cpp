#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall_hook.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <dobby.h>

#include "../hook/hook_slot.h"
#include "../log.h"
#include "BinarySyscallFinder.h"
#include "loader_watch.h"
#include "maps_util.h"
#include "patch_lock.h"
#include "syscall_scan.h"

namespace box::syscall_hook
{
    namespace
    {

        // ---------------------------------------------------------------------------
        // 状态
        // ---------------------------------------------------------------------------

        std::mutex g_hook_mutex;
        std::mutex g_install_mutex;

        std::unordered_map<void *, std::string> g_hooked_sites;

        bool g_hooks_installed = false;
        int g_hooks_count = 0;

        // 简单的 RAII 布尔标记：保证异常/提前返回时也能复位。
        class ScopedFlag
        {
        public:
            explicit ScopedFlag(bool &flag) : flag_(flag) { flag_ = true; }
            ~ScopedFlag() { flag_ = false; }

            ScopedFlag(const ScopedFlag &) = delete;
            ScopedFlag &operator=(const ScopedFlag &) = delete;

        private:
            bool &flag_;
        };

        // ---------------------------------------------------------------------------
        // svc 观察者
        // ---------------------------------------------------------------------------
        //
        // 除了 mprotect，本模块还允许其它模块（crc）在 raw svc 层拦截指定的
        // syscall。观察者表很小（kMaxSvcObservers），注册发生在初始化阶段，
        // 用“先写内容、再 release 递增计数”的方式发布，读侧只用 acquire 加载
        // 计数即可无锁遍历。

        struct SvcObserverEntry
        {
            int syscall_number = -1;
            SvcObserver observer = nullptr;
        };

        SvcObserverEntry g_svc_observers[kMaxSvcObservers];
        std::atomic<int> g_svc_observer_count{0};
        std::mutex g_svc_observer_mutex;

        // 静态号已知时判断是否值得 instrument（运行期号未知的站点一律 instrument）。
        bool svc_observer_wanted(int syscall_number)
        {
            const int count = g_svc_observer_count.load(std::memory_order_acquire);
            for (int i = 0; i < count; ++i)
            {
                if (g_svc_observers[i].syscall_number == syscall_number)
                {
                    return true;
                }
            }
            return false;
        }

        void dispatch_svc_observers(int syscall_number, void *site,
                                    DobbyRegisterContext *context)
        {
            const int count = g_svc_observer_count.load(std::memory_order_acquire);
            for (int i = 0; i < count; ++i)
            {
                const SvcObserverEntry &entry = g_svc_observers[i];
                if (entry.syscall_number != syscall_number || entry.observer == nullptr)
                {
                    continue;
                }
                entry.observer(site, context);
            }
        }

        // ---------------------------------------------------------------------------
        // syscall 扫描 visitor
        // ---------------------------------------------------------------------------

        void on_syscall_instruction(void *address, DobbyRegisterContext *context);

        bool hook_syscall_site(const char *source, int syscall_number, void *site)
        {
            if (site == nullptr)
            {
                return true;
            }

            // 静态号已知（>= 0）时，运行期只会处理 mprotect 和注册过观察者的号，
            // 其余站点永远不会命中，直接跳过。
            //
            // 静态号未知（-1）时不能跳过：应用经常把 syscall 封装成内联汇编、或者用
            // 自定义的调用约定绕开 libc，x8 要到运行期才确定；这类站点恰恰是唯一
            // 需要覆盖的（scanner 解不出号，正是因为它不属于那几种 movz/movk 写法）。
            // 代价是应用 so 里这类站点会全部打上补丁（实测某游戏两个 so 共 164 处），
            // 所以补丁必须等库真正加载完成之后再做，见 loader_watch.cpp 的就绪判据。
            if (syscall_number >= 0 && syscall_number != static_cast<int>(__NR_mprotect) &&
                !svc_observer_wanted(syscall_number))
            {
                return true;
            }

            {
                std::lock_guard<std::mutex> lock(g_hook_mutex);
                if (!g_hooked_sites.emplace(site, source != nullptr ? source : "").second)
                {
                    return true;
                }
            }

            // DobbyInstrument 会改写目标页的页表项并共用 Dobby 内部的执行内存池，
            // 不是线程安全的：加载线程和后台扫描线程可能同时走到这里（见 patch_lock.h）。
            int result = RT_FAILED;
            {
                PatchGuard guard;
                result = DobbyInstrument(site, on_syscall_instruction);
            }
            if (result != RT_SUCCESS)
            {
                std::lock_guard<std::mutex> lock(g_hook_mutex);
                g_hooked_sites.erase(site);
                LOGW("syscall hook: unable to instrument %s at %p (syscall #%d)",
                     source != nullptr ? source : "?", site, syscall_number);
                return true;
            }

            LOGD("syscall hook: instrumented %s at %p (static syscall #%d)",
                 source != nullptr ? source : "?", site, syscall_number);
            return true;
        }

        bool observe_syscall_site(const char *source, int syscall_number, void *site)
        {
            LOGW("syscall scan (mprotect, not hooked): %s at %p static_num=%d",
                 source != nullptr ? source : "?", site, syscall_number);
            return true;
        }

        // ---------------------------------------------------------------------------
        // mprotect
        // ---------------------------------------------------------------------------

        thread_local bool g_in_mprotect_scan = false;

        using MprotectFunction = int (*)(void *, size_t, int);
        box::hook::HookSlot<MprotectFunction> g_mprotect;

        void scan_before_exec_grant(const char *origin, uintptr_t target, size_t length, int prot)
        {
            if ((prot & PROT_EXEC) == 0)
            {
                return;
            }
            if (target == 0 || length == 0 || g_in_mprotect_scan)
            {
                return;
            }
            if (!is_all_executive_mem_syscall_hook_enabled())
            {
                return;
            }

            MemoryRangeState state;
            if (!query_memory_range(target, length, &state))
            {
                LOGW("syscall hook: %s: unable to query [%p, %p)", origin,
                     reinterpret_cast<void *>(target),
                     reinterpret_cast<void *>(target + length));
                return;
            }

            if (!state.fully_mapped || state.all_executable)
            {
                return;
            }

            if (!state.all_readable)
            {
                LOGW("syscall hook: %s: skip scan of unreadable range [%p, %p) +X", origin,
                     reinterpret_cast<void *>(target),
                     reinterpret_cast<void *>(target + length));
                return;
            }

            ScopedFlag scan_guard(g_in_mprotect_scan);
            const int found = scan_memory_range(origin, target, target + length,
                                                observe_syscall_site);

            if (found > 0)
            {
                LOGI("syscall hook: %s grants +X to [%p, %p): found %d syscall instruction(s) "
                     "(not hooked)",
                     origin, reinterpret_cast<void *>(target),
                     reinterpret_cast<void *>(target + length), found);
            }
        }

        void on_syscall_instruction(void *address, DobbyRegisterContext *context)
        {
            if (context == nullptr)
            {
                return;
            }

            const int syscall_number = static_cast<int>(context->general.regs.x8);
            if (syscall_number == static_cast<int>(__NR_mprotect))
            {
                char origin[64] = {};
                snprintf(origin, sizeof(origin), "mprotect@svc %p", address);

                scan_before_exec_grant(origin,
                                       static_cast<uintptr_t>(context->general.regs.x0),
                                       static_cast<uintptr_t>(context->general.regs.x1),
                                       static_cast<int>(context->general.regs.x2));
            }

            // 观察者只在 syscall 号匹配时才跑（通常只有 crc 的 openat 一个）。
            dispatch_svc_observers(syscall_number, address, context);
        }

        int hooked_mprotect(void *address, size_t length, int prot)
        {
            MprotectFunction original = g_mprotect.get();
            if (original == nullptr)
            {
                // 拿不到 trampoline 就直接走 syscall，绝不能让空指针调用崩溃。
                // 安装窗口内（Dobby 已打补丁但 trampoline 尚未发布）会走到这里。
                return static_cast<int>(syscall(__NR_mprotect, address, length, prot));
            }
            scan_before_exec_grant("mprotect@libc", reinterpret_cast<uintptr_t>(address), length, prot);
            return original(address, length, prot);
        }

        // ---------------------------------------------------------------------------
        // 安装
        // ---------------------------------------------------------------------------

        class SuspendGuard
        {
        public:
            SuspendGuard() { loader_watch::suspend(); }
            ~SuspendGuard() { loader_watch::resume(); }

            SuspendGuard(const SuspendGuard &) = delete;
            SuspendGuard &operator=(const SuspendGuard &) = delete;
        };

    } // namespace

    bool register_svc_observer(int syscall_number, SvcObserver observer)
    {
        if (observer == nullptr || syscall_number < 0)
        {
            return false;
        }

        std::lock_guard<std::mutex> lock(g_svc_observer_mutex);
        const int count = g_svc_observer_count.load(std::memory_order_relaxed);
        for (int i = 0; i < count; ++i)
        {
            if (g_svc_observers[i].syscall_number == syscall_number &&
                g_svc_observers[i].observer == observer)
            {
                return true;
            }
        }
        if (count >= kMaxSvcObservers)
        {
            LOGW("syscall hook: svc observer table full (%d), syscall #%d not registered",
                 kMaxSvcObservers, syscall_number);
            return false;
        }

        g_svc_observers[count].syscall_number = syscall_number;
        g_svc_observers[count].observer = observer;
        // release：读侧先 acquire 计数，计数可见时上面对应的表项一定已经写完。
        g_svc_observer_count.store(count + 1, std::memory_order_release);
        LOGI("syscall hook: svc observer #%d registered for syscall #%d", count + 1,
             syscall_number);
        return true;
    }

    int install_raw_syscall_hook()
    {
        std::lock_guard<std::mutex> lock(g_install_mutex);

        if (g_hooks_installed)
        {
            LOGI("syscall hook: hooks already installed (%d)", g_hooks_count);
            return g_hooks_count;
        }

        int installed = 0;

        {
            // 安装期间 Dobby 自己会改页属性、写代码，先挂起加载事件处理。
            SuspendGuard suspend_guard;

            // 1. 加载入口只装 DobbyInstrument 观察点，不改写 dlopen 本身。
            //    这是它与 inline hook 的根本区别：bionic 的 caller_addr 不受影响。
            const int watchers = loader_watch::install(hook_syscall_site);
            installed += watchers;
            g_hooks_installed = watchers > 0;

            // 2. mprotect hook 最后装：安装它之前 Dobby 自己改页属性不应被我们拦到。
            if (!g_mprotect.available())
            {
                void *target = dlsym(RTLD_DEFAULT, "mprotect");
                if (target == nullptr)
                {
                    LOGW("syscall hook: unable to resolve mprotect: %s", dlerror());
                }
                else if (box::hook::install_hook_slot<MprotectFunction>(
                             target, hooked_mprotect, g_mprotect, "mprotect"))
                {
                    ++installed;
                    LOGI("syscall hook: installed hook for mprotect at %p", target);
                }
            }
        }

        g_hooks_count = installed;

        // 只有加载入口观察点装上了才算“可用”：mprotect 装失败不影响应用 so 扫描，
        // 而加载入口装失败时（例如被别的框架先 patch 了）允许下次再试。
        LOGI("syscall hook: installed %d hook(s) (loader entry=%d mprotect=%d)",
             installed, g_hooks_installed ? 1 : 0, g_mprotect.available() ? 1 : 0);

        return installed;
    }

    void preload_init()
    {
        load_all_executive_mem_syscall_hook_from_env();

        install_raw_syscall_hook();

        if (is_android_java_process())
        {
            LOGI("syscall hook: current process is a Virtual Android Application; "
                 "application SO scanning is recorded but not implemented");
            record_virtual_application_libraries();
            return;
        }

        LOGI("syscall hook: current process is a directly started ELF; scanning main executable");
        const int found = scan_main_executable(hook_syscall_site);
        LOGI("syscall hook: main executable scan finished: %d syscall instruction(s)", found);
    }

} // namespace box::syscall
