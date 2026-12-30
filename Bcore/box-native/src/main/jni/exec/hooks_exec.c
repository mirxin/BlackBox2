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
#include <fcntl.h>
#include <limits.h>
#include <stdatomic.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "common/util.h"
#include "common/xdl-bridge.h"
#include "exec/exec.h"
#include "hook/hook.h"
#include "io/io.h"
#include "log.h"

/* execve runs in vfork children: only atomics, .bss scratch and raw syscalls. */
static const char g_system_linker_path[] = "/system/bin/linker64";
#define BOX_EXEC_MAX_ARGV 256
#define BOX_EXEC_TRACE_LINE_LIMIT 200

static _Atomic bool g_ready = false;
static box_exec_shim_paths_t g_shim;

box_hook_slot_t g_exec_execve;
static box_hook_once_t g_exec_install_once = BOX_HOOK_ONCE_INIT;

typedef struct box_exec_argv_scratch {
    char *final_argv[BOX_EXEC_MAX_ARGV];
    const char *source[BOX_EXEC_MAX_ARGV];
    char mapped_program[PATH_MAX];
    char mapped_interpreter[PATH_MAX];
} box_exec_argv_scratch_t;

static box_exec_argv_scratch_t g_argv;
static _Atomic bool g_argv_busy = false;
static _Atomic int g_trace_lines = 0;

static bool acquire_argv_scratch(void) {
    if (!atomic_exchange_explicit(&g_argv_busy, true, memory_order_acq_rel)) {
        return true;
    }
    for (int attempt = 0; attempt < 64; ++attempt) {
        (void) syscall(SYS_sched_yield);
        if (!atomic_exchange_explicit(&g_argv_busy, true, memory_order_acq_rel)) {
            return true;
        }
    }
    return false;
}

static void trace_exec_failure(const char *stage, int error, const char *path) {
    if (!atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return;
    }
    if (atomic_load_explicit(&g_trace_lines, memory_order_relaxed) >=
        BOX_EXEC_TRACE_LINE_LIMIT) {
        return;
    }
    static _Thread_local char trace_buffer[PATH_MAX + 160];
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config == NULL || config->internal_prefix[0] == '\0') {
        return;
    }

    box_fixed_buffer_t path_writer;
    box_fixed_buffer_init(&path_writer, trace_buffer, sizeof(trace_buffer));
    box_fixed_buffer_append(&path_writer, config->internal_prefix);
    box_fixed_buffer_append(&path_writer, "/exec_trace.log");
    if (!path_writer.ok) {
        return;
    }
    const int trace_fd = sys_open(trace_buffer, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (trace_fd < 0) {
        return;
    }

    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, trace_buffer, sizeof(trace_buffer));
    char number[24];

    box_fixed_buffer_append(&writer, "pid=");
    box_util_format_decimal((int) syscall(SYS_getpid), number, sizeof(number));
    box_fixed_buffer_append(&writer, number);
    box_fixed_buffer_append(&writer, " stage=");
    box_fixed_buffer_append(&writer, stage);
    box_fixed_buffer_append(&writer, " errno=");
    box_util_format_decimal(error, number, sizeof(number));
    box_fixed_buffer_append(&writer, number);
    box_fixed_buffer_append(&writer, " path=");
    box_fixed_buffer_append(&writer, path != NULL ? path : "(null)");
    box_fixed_buffer_append_char(&writer, '\n');

    if (writer.ok && writer.length > 0) {
        const long written = syscall(SYS_write, trace_fd, trace_buffer, (long) writer.length);
        if (written > 0) {
            atomic_fetch_add_explicit(&g_trace_lines, 1, memory_order_relaxed);
        }
    }
    sys_close(trace_fd);
}

static int exec_final(const char *path, char *const argv[], char *const envp[]) {
    errno = 0;
    sys_execve(path, argv, envp);
    const int error = errno;
    trace_exec_failure("execve", error, path);
    errno = error;
    return -1;
}

static int finish_exec(const char *target, char *const final_argv[],
                       char *const final_envp[], int saved_errno) {
    atomic_store_explicit(&g_argv_busy, false, memory_order_release);
    errno = saved_errno;
    return exec_final(target, final_argv, final_envp);
}

static bool build_argv(const box_exec_file_info_t *info, const char *program,
                       const char *interpreter, bool expand_script, bool load_is_guest,
                       char *const argv[], const char **program_to_load) {
    const char **source = g_argv.source;
    size_t argc = 0;

    if (expand_script) {
        source[argc++] = interpreter;
        if (info->argument[0] != '\0') {
            source[argc++] = info->argument;
        }
        source[argc++] = program;
    } else {
        source[argc++] = (argv != NULL && argv[0] != NULL) ? argv[0] : *program_to_load;
    }

    for (size_t i = 1; argv != NULL && argv[0] != NULL && argv[i] != NULL; ++i) {
        if (argc + 2 >= BOX_EXEC_MAX_ARGV) {
            return false;
        }
        source[argc++] = argv[i];
    }

    if (load_is_guest) {
        if (argc + 2 >= BOX_EXEC_MAX_ARGV) {
            return false;
        }
        memmove(source + 1, source, argc * sizeof(source[0]));
        source[0] = g_system_linker_path;
        ++argc;
        *program_to_load = g_system_linker_path;
    }

    char **final_argv = g_argv.final_argv;
    for (size_t i = 0; i < argc; ++i) {
        final_argv[i] = (char *) source[i];
    }
    final_argv[argc] = NULL;
    return true;
}

void box_exec_prepare_hook(void) {
    if (atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return;
    }

    box_io_refresh_redirect_snapshot();

    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (box_xdl_address_info((void *) (void (*)(void)) &hooked_execve, &info) &&
        info.dli_fname != NULL) {
        box_exec_resolve_guest_shim(info.dli_fname, &g_shim);
    }

    atomic_store_explicit(&g_ready, true, memory_order_release);
}

static const box_hook_spec_t g_exec_hooks[] = {
        {"execve", &box_hook_publish_to_slot, (dobby_dummy_func_t) &hooked_execve,
         &g_exec_execve, false},
};

void box_exec_preload_init(void) {
    if (!box_hook_once_begin(&g_exec_install_once)) {
        return;
    }
    box_exec_prepare_hook();

    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (box_hook_installer_valid(&installer)) {
        box_hook_installer_install(&installer, g_exec_hooks,
                                   sizeof(g_exec_hooks) / sizeof(g_exec_hooks[0]));
    }
    box_hook_once_finish(&g_exec_install_once);
}

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]) {
    const int entry_errno = errno;

    if (pathname == NULL) {
        errno = EFAULT;
        return -1;
    }
    if (!atomic_load_explicit(&g_ready, memory_order_acquire)) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    if (!acquire_argv_scratch()) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    const char *program =
            box_io_apply_redirect_into(pathname, g_argv.mapped_program, PATH_MAX);
    const bool program_is_guest = box_io_is_virtual_path(program);

    box_exec_file_info_t info;
    box_exec_inspect_exec_file(program, &info);
    const bool is_script = (info.kind == BOX_EXEC_FILE_SCRIPT);
    const bool program_is_elf = (info.kind == BOX_EXEC_FILE_ELF);

    const char *interpreter = NULL;
    bool interpreter_is_guest = false;
    bool interpreter_is_elf = false;
    if (is_script && info.interpreter[0] != '\0') {
        interpreter = box_io_apply_redirect_into(info.interpreter,
                                                 g_argv.mapped_interpreter, PATH_MAX);
        interpreter_is_guest = box_io_is_virtual_path(interpreter);
        interpreter_is_elf = interpreter_is_guest && box_exec_is_elf_file_fast(interpreter);
    }

    const bool expand_script =
            is_script && interpreter != NULL && (program_is_guest || interpreter_is_guest);

    const char *program_to_load = expand_script ? interpreter : program;
    const bool load_is_guest = expand_script ? (interpreter_is_guest && interpreter_is_elf)
                                             : (program_is_guest && program_is_elf);
    const char *guest_elf = load_is_guest ? program_to_load : NULL;

    char *const *effective_argv = argv;
    if (expand_script || load_is_guest) {
        if (!build_argv(&info, program, interpreter, expand_script, load_is_guest, argv,
                        &program_to_load)) {
            trace_exec_failure("argv-overflow", E2BIG, program_to_load);
            return finish_exec(program_to_load, argv, envp, entry_errno);
        }
        effective_argv = g_argv.final_argv;
    }

    const box_io_redirect_snapshot_t *snapshot = box_io_redirect_snapshot();
    const bool virtual_process = snapshot != NULL && snapshot->internal_prefix[0] != '\0';

    box_exec_env_request_t request;
    request.envp = envp;
    request.guest_elf = guest_elf;
    request.inject_guest = program_is_guest || interpreter_is_guest || virtual_process;
    request.shim = &g_shim;

    char *const *effective_envp = box_exec_build_exec_env(&request);
    if (effective_envp == NULL) {
        if (request.inject_guest) {
            trace_exec_failure("env-overflow", E2BIG, program_to_load);
        }
        effective_envp = envp;
    }

    return finish_exec(program_to_load, effective_argv, effective_envp, entry_errno);
}
