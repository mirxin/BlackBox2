#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <sys/syscall.h>

// 装配点：只负责「装什么、按什么顺序装」，不含任何 syscall 语义。
//
// C: 旧实现是 `void box::Syscall::Hooks::install_hooks()`，内部用
//    `if constexpr (!Syscall::kAllExecutiveMemSyscallHook) return;` 做编译期裁剪。
//    C 里没有 if constexpr，改用 `#if` 包裹函数体，语义等价（开关关闭时函数体为空）。
void box_syscall_install_hooks(void) {
#if BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK
    // 补登记 226：只给位图里有的号装站点，不登记等于 svc 级监听永远收不到
    // mprotect。
    box_syscall_mark_intercepted((int)__NR_mprotect);
    box_syscall_install_mprotect_hook();
#endif
}
