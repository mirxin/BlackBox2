#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <sys/syscall.h>

namespace box
{
    // 装配点：只负责「装什么、按什么顺序装」，不含任何 syscall 语义。
    void Syscall::Hooks::install_hooks()
    {
        if constexpr (!Syscall::kAllExecutiveMemSyscallHook)
            return;

        // 补登记 226：只给位图里有的号装站点，不登记等于 svc 级监听永远收不到
        // mprotect。
        Syscall::mark_syscall_intercepted(static_cast<int>(__NR_mprotect));
        install_mprotect_hook();
    }
} // namespace box
