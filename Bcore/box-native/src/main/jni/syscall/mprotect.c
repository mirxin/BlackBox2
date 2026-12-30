/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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

#if BOX_SYSCALL_ALL_EXECUTIVE_MEM_HOOK
static _Thread_local bool g_in_mprotect_scan = false;
#endif

static pthread_mutex_t g_mprotect_mutex = PTHREAD_MUTEX_INITIALIZER;

typedef int (*mprotect_function_t)(void *, size_t, int);
static box_hook_slot_t g_mprotect = BOX_HOOK_SLOT_INIT;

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
    if ((prot & PROT_EXEC) == 0) {
        return;
    }
    if (target == 0 || length == 0 || length > UINTPTR_MAX - target || g_in_mprotect_scan) {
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

    g_in_mprotect_scan = true;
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

    void *target = box_xdl_system_sym("mprotect", NULL);
    if (target == NULL) {
        LOGW("syscall hook: unable to resolve mprotect (not exported by libc.so)");
        pthread_mutex_unlock(&g_mprotect_mutex);
        return 0;
    }

    box_syscall_memory_range_state_t state;
    if (!box_syscall_query_memory_range((uintptr_t)target, sizeof(uint32_t), &state) ||
        !state.fully_mapped || !state.all_executable) {
        LOGW("syscall hook: mprotect at %p is not executable code, skip hooking", target);
        pthread_mutex_unlock(&g_mprotect_mutex);
        return 0;
    }

    const box_hook_install_t request = {
            .symbol = "mprotect",
            .callee = "libc.so",
            .target = target,
            .replacement = (dobby_dummy_func_t)&hooked_mprotect,
            .publish = &box_hook_publish_to_slot,
            .context = &g_mprotect,
            .force_inline = true,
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
