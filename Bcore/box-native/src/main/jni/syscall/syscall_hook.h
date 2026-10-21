#ifndef BOX_SYSCALL_HOOK_H
#define BOX_SYSCALL_HOOK_H

// syscall hook 模块。
//
// preload 阶段完成三件事：
//   1. hook dlopen / android_dlopen_ext：应用 so 加载完成后扫描其中的 svc #0 并
//      安装 Dobby instrumentation（见 syscall_scan.h 的应用 so 定义）；
//   2. 如果当前进程是“直接启动的 ELF”，扫描该 ELF 的 executable PT_LOAD 并 hook；
//   3. Virtual Android Application 分支当前只记录其已加载的应用 so，不扫描
//      （preload 阶段理论上还看不到之后才 dlopen 的 so）。
//
// 运行期：当 all_executive_mem_syscall_hook 打开时，instrumentation 回调里如果发现
// mprotect 试图给一段内存增加 PROT_EXEC，就先扫描这段内存里的 svc #0，
// 但只记录、不 hook（避免对 JIT/动态代码产生副作用）。
namespace box::syscall {

// preload 阶段入口。幂等。
void preload_init();

}  // namespace box::syscall

// 安装 dlopen / android_dlopen_ext / mprotect 监听。幂等。
// 返回成功安装的 hook 数量。
int install_raw_syscall_hook();

#endif  // BOX_SYSCALL_HOOK_H
