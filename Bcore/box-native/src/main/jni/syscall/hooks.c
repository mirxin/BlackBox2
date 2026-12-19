#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <sys/syscall.h>

void box_syscall_install_hooks(void) {
#if BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK
    box_syscall_mark_intercepted((int)__NR_mprotect);
    box_syscall_install_mprotect_hook();
#endif
}
