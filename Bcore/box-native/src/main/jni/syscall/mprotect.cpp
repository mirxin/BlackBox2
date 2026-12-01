#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <cstdint>
#include <cstdio>
#include <dlfcn.h>
#include <mutex>

#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "hook/hook.h"
#include "log.h"

namespace box
{
    namespace
    {
        // 防止扫描过程中再次进入（扫描会读内存、可能触发别的 mprotect 路径）。
        thread_local bool g_in_mprotect_scan = false;

        std::mutex g_mprotect_mutex;

        using MprotectFunction = int (*)(void *, size_t, int);
        Hook::Slot g_mprotect;

        // 扫描只记录，不在 mprotect 返回前插桩：此时页属性还在变，写代码等于在
        // 一个即将被重新映射/回收的窗口里打补丁。真正的插桩由策略层在库加载完成
        // 后统一做。
        bool observe_syscall_site(const char *, int, void *)
        {
            return true;
        }

        void scan_before_exec_grant(const char *origin, uintptr_t target, size_t length,
                                    int prot)
        {
            if constexpr (!Syscall::kAllExecutiveMemSyscallHook)
                return;

            if ((prot & PROT_EXEC) == 0)
                return;
            if (target == 0 || length == 0 || g_in_mprotect_scan)
                return;

            Syscall::MemoryRangeState state;
            if (!Syscall::query_memory_range(target, length, &state))
            {
                LOGW("syscall hook: %s: unable to query [%p, %p)", origin,
                     reinterpret_cast<void *>(target),
                     reinterpret_cast<void *>(target + length));
                return;
            }

            if (!state.fully_mapped || state.all_executable)
                return;

            if (!state.all_readable)
            {
                LOGW("syscall hook: %s: skip scan of unreadable range [%p, %p) +X", origin,
                     reinterpret_cast<void *>(target),
                     reinterpret_cast<void *>(target + length));
                return;
            }

            // RAII：扫完后复位。
            struct ScanGuard
            {
                explicit ScanGuard(bool &flag) : flag_(flag) { flag_ = true; }
                ~ScanGuard() { flag_ = false; }
                ScanGuard(const ScanGuard &) = delete;
                ScanGuard &operator=(const ScanGuard &) = delete;

            private:
                bool &flag_;
            } scan_guard(g_in_mprotect_scan);

            // 目标是「即将变成可执行」的页，此刻还没有 x，所以这里不能要求 x 权限。
            Syscall::scan_memory_range(origin, target, target + length, observe_syscall_site,
                                       nullptr, false);
        }

        int hooked_mprotect(void *address, size_t length, int prot)
        {
            MprotectFunction original =
                reinterpret_cast<MprotectFunction>(Hook::slot_get(g_mprotect));
            if (original == nullptr)
            {
                // 安装窗口内（Dobby 已打补丁但 trampoline 尚未发布）会走到这里：
                // 拿不到 trampoline 就直接走 syscall，绝不能让空指针调用崩溃。
                return static_cast<int>(syscall(__NR_mprotect, address, length, prot));
            }
            scan_before_exec_grant("mprotect@libc", reinterpret_cast<uintptr_t>(address),
                                   length, prot);
            return original(address, length, prot);
        }
    } // namespace

    int Syscall::Hooks::install_mprotect_hook()
    {
        std::lock_guard<std::mutex> lock(g_mprotect_mutex);
        if (Hook::slot_available(g_mprotect))
            return 1;

        void *target = dlsym(RTLD_DEFAULT, "mprotect");
        if (target == nullptr)
        {
            LOGW("syscall hook: unable to resolve mprotect: %s", dlerror());
            return 0;
        }

        // Dobby 会改写函数入口所在整页并重定位入口指令，目标必须是可执行的代码
        // 映射。解析结果落在数据段时直接放弃，而不是让 Dobby 去 mprotect 一个
        // 不相干的页 —— 那种情况下 DobbyCodePatch 里算出来的页基址可能是 0。
        Syscall::MemoryRangeState state;
        if (!Syscall::query_memory_range(reinterpret_cast<uintptr_t>(target),
                                         sizeof(uint32_t), &state) ||
            !state.fully_mapped || !state.all_executable)
        {
            LOGW("syscall hook: mprotect at %p is not executable code, skip hooking", target);
            return 0;
        }

        // 不再自己拿 PatchGuard：Hook::install() 已在 inline 分支里拿锁，把
        // capture → 补丁 → restore 作为整体串行化了。若这里再拿，同一线程会对
        // 不可重入的 patch_mutex 二次加锁，死锁。
        //
        // force_inline：这条 hook 必须进程级生效。它观察的是「谁在给页面授可执行
        // 权限」，调用可能来自任何 ELF，而 PLT/GOT 腿只改调用者自己的 GOT 槽。
        const Hook::Install request = {
            "mprotect",
            "libc.so",
            target,
            reinterpret_cast<dobby_dummy_func_t>(&hooked_mprotect),
            &Hook::publish_to_slot,
            &g_mprotect,
            /*force_inline=*/true,
        };
        if (!Hook::install(request))
            return 0;

        return 1;
    }

    bool Syscall::Hooks::mprotect_hook_installed()
    {
        return Hook::slot_available(g_mprotect);
    }

    void Syscall::Hooks::on_mprotect_syscall(void *site, DobbyRegisterContext *context)
    {
        if (context == nullptr)
            return;

        char origin[64] = {};
        snprintf(origin, sizeof(origin), "mprotect@svc %p", site);

        scan_before_exec_grant(origin,
                               static_cast<uintptr_t>(context->general.regs.x0),
                               static_cast<uintptr_t>(context->general.regs.x1),
                               static_cast<int>(context->general.regs.x2));
    }
} // namespace box
