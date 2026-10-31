#pragma once

// 策略层：哪些 syscall 需要被看到、看到之后通知谁，以及应用 SO 的加载监听。
//
// preload 阶段做三件事：
//   1. 用 DobbyInstrument 在 dlopen / android_dlopen_ext 的**入口**装观察点（只重定位
//      一条指令，不改写函数体），等应用 SO 加载完成后再扫描其中的 svc #0 并插桩。
//      绝不 inline hook dlopen：bionic 用 __builtin_return_address(0) 算 caller_addr，
//      linker 再据此选 namespace；改写返回地址会让 vendor namespace 的库找不到。
//   2. 直接启动的 ELF：扫描它的 executable PT_LOAD。
//   3. Virtual Android Application：扫描已经在 maps 里、且 linker 可见的应用 SO；
//      之后加载的库仍由 dlopen 返回点触发扫描。
//
// 需要强调的边界：本模块只插桩**应用 SO**，libc.so 等系统库不扫。应用调用
// openat()/read() 这类 libc 封装时，svc 在 libc.so 里，不会命中本模块的回调；
// 只有应用自己在 so 里内联（或自带 syscall 封装）的 svc #0 才会被看到。
//
// 安装策略是**全量插桩**：应用 SO 里每个 svc 站点都装 DobbyInstrument，不按号过滤
// （静态解不出号的 -1 站点也装）。要不要为某个号做事推迟到运行期：先查 512 位消费者
// 位图，没登记就立刻返回。登记来源是 register_svc_observer() 与 __NR_mprotect
// （安装时无条件登记，是否真扫描由 exec-mem 监听开关决定）。
// 需要 A/B 排查时可设 BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1，只跳过 -1 站点。
//
// 由于会改写应用 SO 的代码页，补丁必须等库加载完成（linker 可见）之后再做；Dobby
// 安装本身由 syscall_scan.h 的 PatchGuard 串行化。

#include <dobby.h>

namespace box::syscall_hook
{
    /// svc 站点观察者：在目标 syscall 的 svc 指令执行前被调用。
    using SvcObserver = void (*)(void *site, DobbyRegisterContext *context);

    constexpr int kMaxSvcObservers = 16;  // 观察者表容量（open 日志 3 + crc 7 + 余量）
    constexpr int kSyscallMaskBits = 512; // 拦截位图覆盖的 syscall 号

    /// 标记某个 syscall 号需要被 svc 站点观察。必须在 svc 站点安装前调用。
    void mark_syscall_intercepted(int syscall_number);

    /// 该 syscall 号是否被标记（svc 回调的快路径判断）。
    bool is_syscall_intercepted(int syscall_number);

    /// 注册观察者：同一 syscall 号可以注册多个，重复注册会被忽略。
    /// 返回 false 表示表满或参数非法。
    bool register_svc_observer(int syscall_number, SvcObserver observer);

    /// 把一次 svc 命中分发给所有关心该 syscall 号的观察者。
    void dispatch_svc_observers(int syscall_number, void *site,
                                DobbyRegisterContext *context);

    /// 安装加载入口观察点（并在 exec-mem 监听已打开时安装 mprotect 监听）。
    /// 幂等：加载入口装成功后再次调用只返回已安装数量；全部失败则允许重试。
    int install_raw_syscall_hook();

    /// preload 入口。
    void preload_init();
} // namespace box::syscall_hook
