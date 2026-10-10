#ifndef BOX_SYSCALL_MPROTECT_HOOK_H
#define BOX_SYSCALL_MPROTECT_HOOK_H

#include <stdint.h>

// vApp SO 的加载监听与 mprotect syscall 扫描。
//
// 通过 hook android_dlopen_ext，在 vApp SO 加载完成之后扫描其 executable
// mapping 中的 svc #0 指令，识别并 instrument mprotect syscall。
// 目前主要用于验证 syscall hook 的可行性。
//
// 安装函数幂等，可重复调用。
int install_mprotect_syscall_test_hook();

// 已命中的 mprotect syscall 次数。
uint64_t get_mprotect_syscall_hit_count();

namespace box::syscall {

// preload 阶段入口：安装上述加载监听。幂等。
void preload_init();

}  // namespace box::syscall

#endif  // BOX_SYSCALL_MPROTECT_HOOK_H
