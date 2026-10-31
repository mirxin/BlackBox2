#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hooks.h"

#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <mutex>

#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "../../hook/hook_slot.h"
#include "../../log.h"
#include "../syscall_scan.h"

// “内存从 r*-p 转成 r-xp”这条语义只出现在这里。
//
// 两条入口都会走到 scan_before_exec_grant：
//   1. libc mprotect 的 inline hook（只在 exec-mem 监听打开时安装）；
//   2. svc 级 #226 观察点（全量安装的站点里 x8 == __NR_mprotect 的那些）。
// 条件是同一套：prot 带 PROT_EXEC、目标区间原本已映射但不是全可执行、且全可读，
// 才去扫区间里的 svc #0。

namespace box::syscall_hook::hooks
{
    namespace
    {

        // 防止扫描过程中再次进入（扫描会读内存、可能触发别的 mprotect 路径）。
        thread_local bool g_in_mprotect_scan = false;

        std::mutex g_mprotect_mutex;

        using MprotectFunction = int (*)(void *, size_t, int);
        box::hook::HookSlot<MprotectFunction> g_mprotect;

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

        // 扫描只记录，不在 mprotect 返回前插桩：此时页属性还在变，写代码等于在
        // 一个即将被重新映射/回收的窗口里打补丁。真正的插桩由策略层在库加载完成
        // 后统一做。
        bool observe_syscall_site(const char *source, int syscall_number, void *site)
        {
            LOGW("syscall scan (mprotect, not hooked): %s at %p static_num=%d",
                 source != nullptr ? source : "?", site, syscall_number);
            return true;
        }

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
            // 目标是"即将变成可执行"的页，此刻还没有 x，所以这里不能要求 x 权限。
            const int found = scan_memory_range(origin, target, target + length,
                                                observe_syscall_site, nullptr, false);

            if (found > 0)
            {
                LOGI("syscall hook: %s grants +X to [%p, %p): found %d syscall instruction(s) "
                     "(not hooked)",
                     origin, reinterpret_cast<void *>(target),
                     reinterpret_cast<void *>(target + length), found);
            }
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

    } // namespace

    int install_mprotect_hook()
    {
        std::lock_guard<std::mutex> lock(g_mprotect_mutex);
        if (g_mprotect.available())
        {
            return 1;
        }

        void *target = dlsym(RTLD_DEFAULT, "mprotect");
        if (target == nullptr)
        {
            LOGW("syscall hook: unable to resolve mprotect: %s", dlerror());
            return 0;
        }

        // Dobby 会改写函数入口所在整页并重定位入口指令，目标必须是可执行的代码
        // 映射。解析结果落在数据段（或任何非可执行页）时直接放弃，而不是让 Dobby
        // 去 mprotect 一个不相干的页 —— 那种情况下 DobbyCodePatch 里算出来的页基址
        // 可能是 0，直接把安装线程带走。
        MemoryRangeState state;
        if (!query_memory_range(reinterpret_cast<uintptr_t>(target), sizeof(uint32_t), &state) ||
            !state.fully_mapped || !state.all_executable)
        {
            LOGW("syscall hook: mprotect at %p is not executable code, skip hooking", target);
            return 0;
        }

        // 与后台扫描线程的 DobbyInstrument 串行：Dobby 的代码页管理器不是线程安全的。
        PatchGuard patch_guard;
        if (!box::hook::install_hook_slot<MprotectFunction>(target, hooked_mprotect,
                                                            g_mprotect, "mprotect"))
        {
            return 0;
        }

        LOGI("syscall hook: installed hook for mprotect at %p", target);
        return 1;
    }

    bool mprotect_hook_installed()
    {
        return g_mprotect.available();
    }

    void on_mprotect_syscall(void *site, DobbyRegisterContext *context)
    {
        if (context == nullptr)
        {
            return;
        }

        char origin[64] = {};
        snprintf(origin, sizeof(origin), "mprotect@svc %p", site);

        scan_before_exec_grant(origin,
                               static_cast<uintptr_t>(context->general.regs.x0),
                               static_cast<uintptr_t>(context->general.regs.x1),
                               static_cast<int>(context->general.regs.x2));
    }

} // namespace box::syscall_hook::hooks
