#ifndef BOX_SYSCALL_HOOKS_H
#define BOX_SYSCALL_HOOKS_H

// syscall 模块的“具体 hook 实现”目录。
//
// syscall/ 根目录只做四件事：监听 dlopen、扫描 so 里的 svc #0 站点、全量插桩、
// 运行期按号分派（见 syscall_hook.h）。**每个具体 syscall 要干什么，放在这个目录下
// 单独一个文件里**，根目录不出现任何 syscall 语义：
//
//   hooks/mprotect.cpp  转 r-xp 监听：libc mprotect inline hook + svc #226 观察，
//                       目标区间符合条件（>+X 且原本非可执行、可读）时扫描其中的 svc
//   hooks/open.cpp      打印进程打开的文件（svc 级 openat / openat2 观察）
//
// 新增一个 hook 的步骤：在这里加声明 → 新建 hooks/<name>.cpp → 在 hooks.cpp 的
// install_hooks() 里挂上 → 同步 CMakeLists.txt 的 BOX_SYSCALL_SOURCES。
#include <dobby.h>

namespace box::syscall_hook::hooks
{

    // 安装本目录下所有 hook。幂等，内部各自加锁，可在任意线程调用。
    // 由 syscall_hook::install_raw_syscall_hook() 调用。
    void install_hooks();

    // mprotect 监听。**按需安装**：默认配置下不装 libc hook，只在 exec-mem 监听
    // （BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=1 或运行期 set_all_executive_mem_syscall_hook(true)）
    // 打开时才装 —— 装它会把进程里每一次 mprotect 都改道到 Dobby trampoline，
    // 而默认配置下没有任何消费者。
    //
    // 返回 1 表示已安装/安装成功，0 表示失败。幂等。
    int install_mprotect_hook();
    bool mprotect_hook_installed();

    // svc 级 mprotect（x8 == __NR_mprotect）命中时由分派器调用。
    void on_mprotect_syscall(void *site, DobbyRegisterContext *context);

    // 打印进程打开的文件（svc 级 openat / openat2 观察者）。
    //
    // 打印上限由环境变量 BOX_VM_LOG_OPEN 控制：不设 = 前 200 次；0 = 关闭；
    // all = 不限量；其它整数 = 前 N 次。上限是为了避免启动期几万行日志把
    // logcat 缓冲区冲掉（也避免每个 openat 都做一次 /proc 读）。
    void install_open_log();

} // namespace box::syscall_hook::hooks

#endif // BOX_SYSCALL_HOOKS_H
