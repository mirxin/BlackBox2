#ifndef BOX_SYSCALL_HOOK_H
#define BOX_SYSCALL_HOOK_H

// syscall hook 模块的入口。
//
// preload 阶段完成三件事：
//   1. 监听加载入口：用 DobbyInstrument 在 dlopen / android_dlopen_ext 的入口
//      装观察点（只重定位一条指令，不改写函数体），应用 so 加载完成后扫描其中的
//      svc #0 并安装 Dobby instrumentation。
//
//      注意：绝不能 inline hook dlopen。bionic 的 dlopen 用
//      __builtin_return_address(0) 算出 caller_addr，linker 再用它反查调用方
//      所在的 so 并选择 namespace；inline hook 会把 caller_addr 变成本库里的
//      地址，namespace 随之变成应用的 namespace，vendor namespace 里的库就
//      找不到了（典型日志：qdgralloc: Failed to load libadreno_utils.so）。
//      实现细节见 loader_watch.h。
//   2. 如果当前进程是“直接启动的 ELF”，扫描该 ELF 的 executable PT_LOAD 并 hook；
//   3. Virtual Android Application 分支当前只记录其已加载的应用 so，不扫描
//      （preload 阶段理论上还看不到之后才 dlopen 的 so）。
//
// 运行期：当 all_executive_mem_syscall_hook 打开时，mprotect 增加 PROT_EXEC 前
// 先扫描目标内存里的 svc #0，但只记录、不 hook（避免对 JIT/动态代码产生副作用）。
//
// 安装策略：
//   - 静态号为 __NR_mprotect 的站点一定装（mprotect 监听）；
//   - 其它静态号，只有本模块或别的模块通过 register_svc_observer 注册过才装；
//   - 静态号无法确定的站点（-1，运行期看 x8）一律装：应用常把 syscall 内联封装，
//     号要到运行期才知道，这正是需要覆盖的部分。
// 由于会真的改写应用 so 的代码页，补丁必须等库加载完成（linker 可见）之后再做，
// 见 loader_watch.cpp 里的就绪判据；Dobby 安装本身用 patch_lock.h 串行化。
//
// 本文件只保留“安装策略 + mprotect 监听”，加载入口/返回点的观察逻辑在
// loader_watch，扫描与判定逻辑在 syscall_scan，Dobby 安装锁在 patch_lock.h。
//
// 其它模块如果需要在 raw svc 层做事（例如 crc 模块要改写 openat 的路径），
// 通过 register_svc_observer 注册观察者，不必自己再扫一遍 so。
#include <dobby.h>

namespace box::syscall_hook
{

    // preload 阶段入口。幂等。
    void preload_init();

    // 被 instrument 的 svc 指令在运行期 syscall 号等于 syscall_number 时回调。
    //
    // 必须在“之后加载的 so”出现之前注册才能覆盖它们；注册本身随时可以调用，
    // 只是已经扫描过、并因为 syscall 号不匹配而被跳过的 so 不会被重新扫描
    // （扫描结果按文件去重，见 syscall_scan.cpp）。
    //
    // 回调运行在 Dobby 的前置处理里：不要做阻塞操作，不要调用可能被本框架 hook
    // 的 libc 函数；需要系统调用时用 syscall(2)。
    using SvcObserver = void (*)(void *site, DobbyRegisterContext *context);

    constexpr int kMaxSvcObservers = 8;

    // 注册观察者。返回 false 表示参数非法或观察者表已满。
    // 同一个 (syscall_number, observer) 重复注册是幂等的。
    bool register_svc_observer(int syscall_number, SvcObserver observer);

    // 安装加载入口观察点（dlopen / android_dlopen_ext）与 mprotect 监听。
    //
    // 幂等：加载入口安装成功之后再次调用只返回已安装数量。
    // 加载入口全部安装失败时不会标记为完成，允许下次重试。
    // 返回成功安装的 hook 数量。
    int install_raw_syscall_hook();

} // namespace box::syscall

#endif // BOX_SYSCALL_HOOK_H
