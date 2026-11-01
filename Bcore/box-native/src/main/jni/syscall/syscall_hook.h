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
// 安装策略是**按消费者选择**：只给“已经有模块登记”的 syscall 号装 DobbyInstrument，
// 并且静态解不出号的站点（-1）默认跳过。
//
// 曾经的策略是“全量插桩”——应用 SO 里每个 svc 站点都装，理由是这样漏装之后补不
// 回来（扫描按文件去重）。但这会改写应用 SO 的代码字节，破坏自带完整性校验或按字节
// 特征（AOB / signature scan）定位函数的应用：实测 libil2cpp.so 被全量改写后，Mod
// 打出 "AOB expected 1 match, found 0"，随后它的 patch 落在错位置，几秒后 SIGSEGV。
// 所以改成默认只装消费者关心的号；要恢复老行为做 A/B 时设
// BOX_VM_SYSCALL_INSTRUMENT_ALL=1，该模式下再设
// BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1 可只排除 -1 站点。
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
