#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hooks.h"

#include <sys/syscall.h>

#include "../svc_dispatch.h"
#include "../syscall_scan.h"

// hooks/ 目录的装配点：只负责“装什么、按什么顺序装”，不含任何 syscall 语义。
// 根目录的 syscall_hook::install_raw_syscall_hook() 只调这一个函数。

namespace box::syscall_hook::hooks
{

    void install_hooks()
    {
        // 226 永远算“已登记”：exec-mem 监听可能是 preload 之后才打开的，而 svc 级
        // 分派一旦装好就不再回头补登记。真正扫不扫描由 scan_before_exec_grant 内部
        // 的 is_all_executive_mem_syscall_hook_enabled() 决定（默认关闭时一条判断返回）。
        mark_syscall_intercepted(static_cast<int>(__NR_mprotect));

        // libc mprotect 的 inline hook 按需安装：监听打开时（含运行期打开）才补装。
        set_exec_mem_hook_installer(&install_mprotect_hook);
        if (is_all_executive_mem_syscall_hook_enabled())
        {
            install_mprotect_hook();
        }

        // 打开文件的打印：始终装（svc 级观察者，自带打印上限）。
        install_open_log();
    }

} // namespace box::syscall_hook::hooks
