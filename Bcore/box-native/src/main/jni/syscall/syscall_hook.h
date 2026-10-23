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
// 本文件只保留“安装策略 + mprotect 监听”，加载入口/返回点的观察逻辑在
// loader_watch，扫描与判定逻辑在 syscall_scan。
namespace box::syscall
{

    // preload 阶段入口。幂等。
    void preload_init();

    // 安装加载入口观察点（dlopen / android_dlopen_ext）与 mprotect 监听。
    //
    // 幂等：加载入口安装成功之后再次调用只返回已安装数量。
    // 加载入口全部安装失败时不会标记为完成，允许下次重试。
    // 返回成功安装的 hook 数量。
    int install_raw_syscall_hook();

} // namespace box::syscall

#endif // BOX_SYSCALL_HOOK_H
