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

// 内核看不到虚拟根：shebang 解释器、DT_RUNPATH、访客 ELF 的 SELinux 权限都得在进内核前
// 补齐；execve 常在 vfork 子进程里，故只碰原子量、.bss 与裸 syscall。

// linker64 PROGRAM [ARGS]
static const char g_system_linker_path[] = "/system/bin/linker64";
#define BOX_EXEC_MAX_ARGV 256
#define BOX_EXEC_TRACE_LINE_LIMIT 200

static _Atomic bool g_ready = false;
static box_exec_shim_paths_t g_shim;

// 原始实现槽与安装闸门都由本模块独占：execve 的 hook 归 exec 安装，
// io 的表里不再有 execve 这一条。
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

static _Atomic int g_trace_fd = -1;
static _Atomic int g_trace_lines = 0;

static void trace_exec_failure(const char *stage, int error, const char *path) {
    if (!atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return;
    }
    if (atomic_load_explicit(&g_trace_lines, memory_order_relaxed) >=
        BOX_EXEC_TRACE_LINE_LIMIT) {
        return;
    }
    // 路径与日志行不在同一时刻使用，共用一份每线程缓冲，省一份 PATH_MAX 的静态
    // TLS（§5.5：bionic 静态 TLS 从线程栈切）。
    static _Thread_local char trace_buffer[PATH_MAX + 160];
    int trace_fd = atomic_load_explicit(&g_trace_fd, memory_order_acquire);
    if (trace_fd < 0) {
        const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
        if (config == NULL || config->internal_prefix[0] == '\0') {
            return;
        }
        // C: 旧实现是 thread_local char 数组，C 里用 _Thread_local，语义相同（vfork 子
        //    进程只有一个线程，栈上的线程局部量不会跨进程共享）。
        box_fixed_buffer_t path_writer;
        box_fixed_buffer_init(&path_writer, trace_buffer, PATH_MAX);
        box_fixed_buffer_append(&path_writer, config->internal_prefix);
        box_fixed_buffer_append(&path_writer, "/exec_trace.log");
        if (!path_writer.ok) {
            return;
        }
        trace_fd = sys_open(trace_buffer, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (trace_fd < 0) {
            // 记住失败，别再 open
            atomic_store_explicit(&g_trace_fd, trace_fd, memory_order_release);
            return;
        }
        int expected = -1;
        if (!atomic_compare_exchange_strong_explicit(&g_trace_fd, &expected, trace_fd,
                                                     memory_order_acq_rel,
                                                     memory_order_acquire)) {
            if (expected >= 0) {
                sys_close(trace_fd);
                trace_fd = expected;
            } else {
                // 另一个线程已经把「打开失败」记进全局；这次新开的 fd 必须关掉，
                // 否则既泄漏 fd 又会绕过全局的失败标记继续写。
                sys_close(trace_fd);
                return;
            }
        }
    }

    box_fixed_buffer_t writer;
    box_fixed_buffer_init(&writer, trace_buffer, sizeof(trace_buffer));
    char number[24];

    box_fixed_buffer_append(&writer, "pid=");
    // vfork 子进程里只走裸 syscall，不碰 libc 包装（write/getpid 可能在别处被 hook 或取锁）。
    box_util_format_decimal((int)syscall(SYS_getpid), number, sizeof(number));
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
        const long ignored =
                syscall(SYS_write, trace_fd, trace_buffer, (long)writer.length);
        (void)ignored;
        atomic_fetch_add_explicit(&g_trace_lines, 1, memory_order_relaxed);
    }
}

static int exec_final(const char *path, char *const argv[], char *const envp[]) {
    errno = 0;
    sys_execve(path, argv, envp);
    const int error = errno;
    trace_exec_failure("execve", error, path);
    errno = error;
    return -1;
}

// 释放 argv 占用标记后落到真正的 execve。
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
        source[argc++] = *program_to_load;
    }

    // argv[0] == NULL 时 Linux 视作空 argv：不能读 argv[1]（越界读）。
    for (size_t i = 1; argv[0] != NULL && argv[i] != NULL; ++i) {
        if (argc + 2 >= BOX_EXEC_MAX_ARGV) {
            return false;
        }
        source[argc++] = argv[i];
    }

    // 程序看到的 argv 仍是 [PROGRAM, ARGS...]：linker64 只插在最前。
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
        final_argv[i] = (char *)source[i];
    }
    final_argv[argc] = NULL;
    return true;
}

void box_exec_prepare_hook(void) {
    if (atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return;
    }

    box_io_refresh_redirect_snapshot();

    // 反查本库所在目录：execve 要在 vfork 子进程里把访客 ELF 换成 linker64 + shim，
    // 而 shim 与本库同目录。用 xDL 而不是 dladdr —— 本库是 LD_PRELOAD 注入的，
    // dladdr 只认 .dynsym，拿不到时 shim 路径会整体缺失。
    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (box_xdl_address_info((void *)(void (*)(void))&hooked_execve, &info) &&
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
    // prepare 必须在装 hook 之前：execve hook 在 vfork 子进程里跑，只能读现成的
    // shim 路径与重定向快照。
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
    const int entry_errno = errno;  // 下面的探测会改 errno，回退时还原

    if (pathname == NULL) {
        errno = EFAULT;
        return -1;
    }
    if (!atomic_load_explicit(&g_ready, memory_order_acquire)) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    if (atomic_exchange_explicit(&g_argv_busy, true, memory_order_acquire)) {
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
        interpreter_is_elf = box_exec_is_elf_file_fast(interpreter);
    }

    // 解释器或脚本在虚拟树里内核执行不了：shebang 必须自己展开。
    const bool expand_script =
            is_script && interpreter != NULL && (program_is_guest || interpreter_is_guest);

    const char *program_to_load = expand_script ? interpreter : program;
    const bool load_is_guest = expand_script ? (interpreter_is_guest && interpreter_is_elf)
                                             : (program_is_guest && program_is_elf);
    const char *guest_elf = load_is_guest ? program_to_load : NULL;

    if (argv == NULL) {
        return finish_exec(program_to_load, NULL, envp, entry_errno);
    }

    char *const *effective_argv = argv;
    if (expand_script || load_is_guest) {
        if (!build_argv(&info, program, interpreter, expand_script, load_is_guest, argv,
                        &program_to_load)) {
            trace_exec_failure("argv-overflow", E2BIG, program_to_load);
            return finish_exec(program_to_load, argv, envp, entry_errno);
        }
        effective_argv = g_argv.final_argv;
    }

    // 虚拟进程 exec 系统程序时子孙没有 LD_PRELOAD，只能靠 BOX_VPID 让构造函数重新取回
    // clientconfig。
    const box_io_redirect_snapshot_t *snapshot = box_io_redirect_snapshot();
    const bool virtual_process = snapshot != NULL && snapshot->internal_prefix[0] != '\0';

    // C: 旧实现是 Exec::ExecEnvRequest，字段逐个赋值；C 里同样逐个赋值（不能整体零
    //    初始化，因为要保留 aggregation 顺序之外的默认值语义 —— 这里所有字段都显式赋值）。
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
