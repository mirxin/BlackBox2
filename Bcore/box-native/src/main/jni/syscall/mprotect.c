#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "common/xdl-bridge.h"
#include "hook/hook.h"
#include "log.h"

// C: 旧文件是 box::Syscall::Hooks 的静态成员 + 无名 namespace。C 里：
//    - thread_local bool -> static _Thread_local（语义相同）；
//    - std::mutex -> 文件作用域 pthread_mutex_t；
//    - Hook::Slot -> box_hook_slot_t（hook.h 已定义），
//      Hook::slot_get / slot_available / publish_to_slot -> box_hook_slot_get /
//      box_hook_slot_available / box_hook_publish_to_slot；
//    - Hook::Install -> box_hook_install_t + box_hook_install_request；
//    - ScanGuard（RAII）-> 显式置位 / 复位，函数单出口 goto done。

// 防止扫描过程中再次进入（扫描会读内存、可能触发别的 mprotect 路径）。
//
// 只在开关打开时有引用点，一起 `#if` 掉，避免 -Wunused-variable。
#if BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK
static _Thread_local bool g_in_mprotect_scan = false;
#endif

static pthread_mutex_t g_mprotect_mutex = PTHREAD_MUTEX_INITIALIZER;

typedef int (*mprotect_function_t)(void *, size_t, int);
static box_hook_slot_t g_mprotect = BOX_HOOK_SLOT_INIT;

// 扫描只记录，不在 mprotect 返回前插桩：此时页属性还在变，写代码等于在
// 一个即将被重新映射/回收的窗口里打补丁。真正的插桩由策略层在库加载完成
// 后统一做。
//
// C: 开关关闭时这个回调没有任何引用点，用 #if 一起裁掉，避免 -Wunused-function。
#if BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK
static bool observe_syscall_site(const char *source, int syscall_number, void *site) {
    (void)source;
    (void)syscall_number;
    (void)site;
    return true;
}
#endif

static void scan_before_exec_grant(const char *origin, uintptr_t target, size_t length,
                                   int prot) {
#if BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK
    // C: 旧实现是 `if constexpr (!kAllExecutiveMemSyscallHook) return;`，C 里用
    //    `#if` 把整段排除，编译期裁剪语义一致。
    if ((prot & PROT_EXEC) == 0) {
        return;
    }
    if (target == 0 || length == 0 || g_in_mprotect_scan) {
        return;
    }

    box_syscall_memory_range_state_t state;
    if (!box_syscall_query_memory_range(target, length, &state)) {
        LOGW("syscall hook: %s: unable to query [%p, %p)", origin, (void *)target,
             (void *)(target + length));
        return;
    }

    if (!state.fully_mapped || state.all_executable) {
        return;
    }

    if (!state.all_readable) {
        LOGW("syscall hook: %s: skip scan of unreadable range [%p, %p) +X", origin,
             (void *)target, (void *)(target + length));
        return;
    }

    // RAII：扫完后复位。
    //
    // C: 旧的 ScanGuard 是「构造置 true / 析构置 false」的作用域守卫。这里显式
    //    置位再复位。走到这里时 g_in_mprotect_scan 必然是 false（上面刚判过），
    //    所以复位成 false 与析构里的写法逐字一致。
    g_in_mprotect_scan = true;

    // 目标是「即将变成可执行」的页，此刻还没有 x，所以这里不能要求 x 权限。
    box_syscall_scan_memory_range(origin, target, target + length, observe_syscall_site, NULL,
                                  false);

    g_in_mprotect_scan = false;
#else
    (void)origin;
    (void)target;
    (void)length;
    (void)prot;
#endif
}

static int hooked_mprotect(void *address, size_t length, int prot) {
    mprotect_function_t original = (mprotect_function_t)box_hook_slot_get(&g_mprotect);
    if (original == NULL) {
        // 安装窗口内（Dobby 已打补丁但 trampoline 尚未发布）会走到这里：
        // 拿不到 trampoline 就直接走 syscall，绝不能让空指针调用崩溃。
        return (int)syscall(__NR_mprotect, address, length, prot);
    }
    scan_before_exec_grant("mprotect@libc", (uintptr_t)address, length, prot);
    return original(address, length, prot);
}

int box_syscall_install_mprotect_hook(void) {
    pthread_mutex_lock(&g_mprotect_mutex);
    if (box_hook_slot_available(&g_mprotect)) {
        pthread_mutex_unlock(&g_mprotect_mutex);
        return 1;
    }

    // mprotect 是 libc 的导出符号，按库查（不经调用者命名空间）比 dlsym 稳：
    // 虚拟化环境下访客 so 可以导出同名符号，dlsym(RTLD_DEFAULT) 会先命中它。
    void *target = box_xdl_system_sym("mprotect", NULL);
    if (target == NULL) {
        LOGW("syscall hook: unable to resolve mprotect (not exported by libc.so)");
        pthread_mutex_unlock(&g_mprotect_mutex);
        return 0;
    }

    // Dobby 会改写函数入口所在整页并重定位入口指令，目标必须是可执行的代码
    // 映射。解析结果落在数据段时直接放弃，而不是让 Dobby 去 mprotect 一个
    // 不相干的页 —— 那种情况下 DobbyCodePatch 里算出来的页基址可能是 0。
    box_syscall_memory_range_state_t state;
    if (!box_syscall_query_memory_range((uintptr_t)target, sizeof(uint32_t), &state) ||
        !state.fully_mapped || !state.all_executable) {
        LOGW("syscall hook: mprotect at %p is not executable code, skip hooking", target);
        pthread_mutex_unlock(&g_mprotect_mutex);
        return 0;
    }

    // 不再自己拿 PatchGuard：box_hook_install_request() 已在 inline 分支里拿锁，把
    // capture → 补丁 → restore 作为整体串行化了。若这里再拿，同一线程会对
    // 不可重入的 patch_mutex 二次加锁，死锁。
    //
    // force_inline：这条 hook 必须进程级生效。它观察的是「谁在给页面授可执行
    // 权限」，调用可能来自任何 ELF，而 PLT/GOT 腿只改调用者自己的 GOT 槽。
    const box_hook_install_t request = {
            .symbol = "mprotect",
            .callee = "libc.so",
            .target = target,
            .replacement = (dobby_dummy_func_t)&hooked_mprotect,
            .publish = &box_hook_publish_to_slot,
            .context = &g_mprotect,
            /*force_inline=*/ .force_inline = true,
    };
    const bool installed = box_hook_install_request(&request);
    pthread_mutex_unlock(&g_mprotect_mutex);
    if (!installed) {
        return 0;
    }

    return 1;
}

bool box_syscall_mprotect_hook_installed(void) {
    return box_hook_slot_available(&g_mprotect);
}

void box_syscall_on_mprotect(void *site, DobbyRegisterContext *context) {
    if (context == NULL) {
        return;
    }

    char origin[64] = {0};
    snprintf(origin, sizeof(origin), "mprotect@svc %p", site);

    scan_before_exec_grant(origin, (uintptr_t)context->general.regs.x0,
                           (uintptr_t)context->general.regs.x1,
                           (int)context->general.regs.x2);
}
