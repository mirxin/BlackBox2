#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hooks.h"

#include <sys/syscall.h>

#include "../syscall_hook.h"
#include "../syscall_scan.h"

// hooks/ 目录的装配点：只负责“装什么、按什么顺序装”，不含任何 syscall 语义。
// 根目录的 syscall_hook::install_raw_syscall_hook() 只调这一个函数。

namespace box::syscall_hook::hooks
{

    void install_hooks()
    {
        // 226 只在 exec-mem 监听打开时才登记。
        //
        // 到这里登记等于“允许给这个号插桩”（hook_syscall_site 只装有消费者的号），
        // 而插桩会改写应用 SO 的代码字节。监听从 preload 到进程结束都关闭时，为
        // 226 装站点没有任何运行期收益，却可能破坏应用自带的完整性校验与按字节
        // 特征定位函数的逻辑（实测 Mod 的 AOB 扫描会找不到特征码）。所以这里跟
        // 开关走，不再无条件登记。
        //
        // 监听可以在 preload 之后由 JNI 打开（set_all_executive_mem_syscall_hook），
        // 那时补登记并补装 libc hook；已经扫过的库不会回头补装 svc 站点，这是已知
        // 且可接受的边界（那时 svc 级监听只覆盖之后加载的库）。
        set_exec_mem_hook_installer(&install_mprotect_hook);
        if (is_all_executive_mem_syscall_hook_enabled())
        {
            mark_syscall_intercepted(static_cast<int>(__NR_mprotect));
            install_mprotect_hook();
        }

        // 打开文件的打印：默认关闭（kDefaultLogLimit = 0）。打开时会登记 openat
        // 观察者，从而允许 openat 站点被插桩 —— 那是诊断行为，不是生产行为。
        install_open_log();
    }

} // namespace box::syscall_hook::hooks
