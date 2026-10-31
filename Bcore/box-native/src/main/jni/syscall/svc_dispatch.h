#ifndef BOX_SYSCALL_SVC_DISPATCH_H
#define BOX_SYSCALL_SVC_DISPATCH_H

// svc 运行期分派：安装阶段不挑号，这里决定“这一次 svc 要不要处理”。
//
// syscall 模块对应用 so 的安装是**全量**的（见 syscall_hook.h 的安装策略）：
// 扫描到的每一个 svc 站点都装 DobbyInstrument，不管静态能不能解出 syscall 号。
// 取舍发生在运行期：
//
//   1. on_syscall_instruction（syscall_hook.cpp）读出 x8；
//   2. is_syscall_intercepted(nr) 查 512 位消费者位图；
//   3. 没登记 → 立刻返回，Dobby 的 relay 继续在重定位代码里执行原 svc；
//      登记过 → 走 mprotect 扫描 / dispatch_svc_observers 分发给注册者。
//
// 位图是 std::atomic<uint64_t> 裸数组：读侧一条 acquire 加载 + 位与，写侧只发生在
// 注册观察者、打开 exec-mem 监听这些冷路径上，所以 hot path 上没有锁、没有表遍历，
// 也没有“先判断有没有消费者再决定装不装”的分支。
#include <dobby.h>

namespace box::syscall_hook
{

    // 位图覆盖的 syscall 号上限。aarch64 上 __NR_* 最大约 460（process_mrelease），
    // 512 位留了余量；越界的号一律视为“没人登记”。
    constexpr int kSyscallMaskBits = 512;

    // 被 instrument 的 svc 指令在运行期 syscall 号等于 syscall_number 时回调。
    //
    // 回调运行在 Dobby 的前置处理里：不要做阻塞操作，不要调用可能被本框架 hook
    // 的 libc 函数；需要系统调用时用 syscall(2)。回调里改 context 的寄存器可以
    // 影响原指令的执行（Dobby 随后会在重定位代码里执行原 svc）。
    using SvcObserver = void (*)(void *site, DobbyRegisterContext *context);

    constexpr int kMaxSvcObservers = 8;

    // 登记 / 查询“这个号有人要”。register_svc_observer 会自动登记，这里另外暴露
    // 出来是给 mprotect 用的：__NR_mprotect 在安装时无条件登记，是否真的扫描由
    // exec-mem 监听开关决定（监听可能运行期才打开）。
    void mark_syscall_intercepted(int syscall_number);
    bool is_syscall_intercepted(int syscall_number);

    // 注册观察者。返回 false 表示参数非法或观察者表已满。
    // 同一个 (syscall_number, observer) 重复注册是幂等的。
    //
    // 注册 = 在运行期位图上登记一个号：svc 站点是全量安装的，所以即使目标 so
    // 在本调用之前就已经扫描过，注册之后它的站点也会立刻开始命中（不需要重新
    // 扫描，也不需要重启进程）。
    bool register_svc_observer(int syscall_number, SvcObserver observer);

    // 把一次 svc 命中分发给该号上注册的所有观察者。调用方需先确认
    // is_syscall_intercepted() 为真。
    void dispatch_svc_observers(int syscall_number, void *site, DobbyRegisterContext *context);

} // namespace box::syscall_hook

#endif // BOX_SYSCALL_SVC_DISPATCH_H
