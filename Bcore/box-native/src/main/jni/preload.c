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
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>

#include "config/config.h"
#include "exec/exec.h"
#include "hide/hide.h"
#include "crc/crc.h"
#include "hook/hook.h"
#include "io/io.h"
#include "link/link.h"
#include "log.h"
#include "preload.h"
#include "syscall/syscall.h"
#include "vm_vpid.h"

// Module order is fixed: link -> hide -> io -> exec -> syscall.
static pthread_mutex_t g_run_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_run_cond = PTHREAD_COND_INITIALIZER;
static int g_run_state = 0;
static pid_t g_run_pid = 0;
static pthread_t g_run_thread;

static void run_modules(void) {
    LOGI("preload: initializing modules in pid %d", (int)getpid());

    box_hook_log_config();
    if (!box_hook_prepare()) {
        LOGW("preload: PLT hook backend unavailable; inline backend (%s) only",
             box_hook_inline_backend_name());
    }
    box_link_preload_init();
    box_hide_preload_init();
    box_io_preload_init();
    box_exec_preload_init();
    box_syscall_preload_init();
    box_crc_preload_init();
}

int box_preload_run(void) {
    pthread_mutex_lock(&g_run_mutex);
    for (;;) {
        if (g_run_state == 2) {
            pthread_mutex_unlock(&g_run_mutex);
            LOGD("preload: already executed; skip");
            return 0;
        }
        if (g_run_state == 1) {
            if (g_run_pid != getpid() || pthread_equal(g_run_thread, pthread_self())) {
                pthread_mutex_unlock(&g_run_mutex);
                return 0;
            }
            pthread_cond_wait(&g_run_cond, &g_run_mutex);
            continue;
        }
        g_run_state = 1;
        g_run_pid = getpid();
        g_run_thread = pthread_self();
        pthread_mutex_unlock(&g_run_mutex);
        break;
    }

    run_modules();

    pthread_mutex_lock(&g_run_mutex);
    g_run_state = 2;
    g_run_pid = 0;
    pthread_cond_broadcast(&g_run_cond);
    pthread_mutex_unlock(&g_run_mutex);
    return BOX_PRELOAD_MODULE_COUNT;
}

bool box_preload_is_enabled(void) {
    const char *value = getenv(BOX_PRELOAD_VPID_ENV_NAME);
    if (value == NULL || value[0] == '\0') {
        return false;
    }
    errno = 0;
    char *end = NULL;
    const long parsed = strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' || parsed < 0 || parsed > 0x7FFFFFFFL) {
        return false;
    }
    return true;
}

__attribute__((constructor)) void vm_preload_init(void) {
    if (!box_preload_is_enabled()) {
        return;
    }
    box_preload_run();
}
