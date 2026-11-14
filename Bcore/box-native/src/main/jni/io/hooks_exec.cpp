#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atomic>

#include "exec_env.h"
#include "exec_shim.h"
#include "exec_util.h"
#include "io_hooks.h"
#include "io_state.h"
#include "io_util.h"
#include "log.h"
#include "redirect.h"
#include "syscall_util.h"

// 内核看不到虚拟根，且 shebang 解释器、DT_RUNPATH、访客 ELF 的 SELinux 执行权限都必须
// 在进内核前补齐。execve 常跑在 vfork 子进程里，所以只碰原子量、.bss 与裸 syscall。
namespace box::io {
namespace {

constexpr char kSystemLinkerPath[] = "/system/bin/linker64";  // linker64 PROGRAM [ARGS]
constexpr size_t kMaxArgv = 256;
constexpr int kTraceLineLimit = 200;

struct ExecState {
    std::atomic<bool> ready{false};
};

ExecState g_state{};
ShimPaths g_shim{};

struct ArgvScratch {
    char *final_argv[kMaxArgv];
    const char *source[kMaxArgv];
    char mapped_program[PATH_MAX];
    char mapped_interpreter[PATH_MAX];
};

ArgvScratch g_argv{};
std::atomic<bool> g_argv_busy{false};

std::atomic<int> g_trace_fd{-1};
std::atomic<int> g_trace_lines{0};

void trace_exec_failure(const char *stage, int error, const char *path) {
    if (!g_state.ready.load(std::memory_order_acquire)) {
        return;
    }
    if (g_trace_lines.load(std::memory_order_relaxed) >= kTraceLineLimit) {
        return;
    }
    int trace_fd = g_trace_fd.load(std::memory_order_acquire);
    if (trace_fd < 0) {
        const RedirectSnapshot *config = redirect_snapshot();
        if (config == nullptr || config->internal_prefix[0] == '\0') {
            return;
        }
        thread_local char trace_path[PATH_MAX];
        FixedBuffer path_writer{trace_path, sizeof(trace_path)};
        path_writer.append(config->internal_prefix);
        path_writer.append("/exec_trace.log");
        if (!path_writer.ok) {
            return;
        }
        trace_fd = sys_open(trace_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (trace_fd < 0) {
            g_trace_fd.store(trace_fd, std::memory_order_release);  // 记住失败，别再 open
            return;
        }
        int expected = -1;
        if (!g_trace_fd.compare_exchange_strong(expected, trace_fd,
                                                std::memory_order_acq_rel,
                                                std::memory_order_acquire)) {
            if (expected >= 0) {
                sys_close(trace_fd);
                trace_fd = expected;
            }
        }
    }

    thread_local char line[PATH_MAX + 160];
    FixedBuffer writer{line, sizeof(line)};
    char number[24];

    writer.append("pid=");
    format_decimal(getpid(), number, sizeof(number));
    writer.append(number);
    writer.append(" stage=");
    writer.append(stage);
    writer.append(" errno=");
    format_decimal(error, number, sizeof(number));
    writer.append(number);
    writer.append(" path=");
    writer.append(path != nullptr ? path : "(null)");
    writer.append_char('\n');

    if (writer.ok && writer.length > 0) {
        const ssize_t ignored = write(trace_fd, line, writer.length);
        (void) ignored;
        g_trace_lines.fetch_add(1, std::memory_order_relaxed);
    }
}

int exec_final(const char *path, char *const argv[], char *const envp[]) {
    errno = 0;
    sys_execve(path, argv, envp);
    const int error = errno;
    trace_exec_failure("execve", error, path);
    errno = error;
    return -1;
}

// 返回 false 表示超出 kMaxArgv，调用方回退原 argv。
bool build_argv(const ExecFileInfo &info, const char *program,
                const char *interpreter, bool expand_script, bool load_is_guest,
                char *const argv[], const char **program_to_load) {
    const char *(&source)[kMaxArgv] = g_argv.source;
    size_t argc = 0;

    if (expand_script) {
        source[argc++] = interpreter;
        if (info.argument[0] != '\0') {
            source[argc++] = info.argument;
        }
        source[argc++] = program;
    } else {
        source[argc++] = *program_to_load;
    }

    for (size_t i = 1; argv[i] != nullptr; ++i) {
        if (argc + 2 >= kMaxArgv) {
            return false;
        }
        source[argc++] = argv[i];
    }

    // 程序看到的 argv 仍是 [PROGRAM, ARGS...]，linker64 只是被插到最前面。
    if (load_is_guest) {
        if (argc + 2 >= kMaxArgv) {
            return false;
        }
        memmove(source + 1, source, argc * sizeof(source[0]));
        source[0] = kSystemLinkerPath;
        ++argc;
        *program_to_load = kSystemLinkerPath;
    }

    char *(&final_argv)[kMaxArgv] = g_argv.final_argv;
    for (size_t i = 0; i < argc; ++i) {
        final_argv[i] = const_cast<char *>(source[i]);
    }
    final_argv[argc] = nullptr;
    return true;
}

}  // namespace

void prepare_exec_hook() {
    if (g_state.ready.load(std::memory_order_acquire)) {
        return;
    }

    refresh_redirect_snapshot();

    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&hooked_execve), &info) != 0 &&
        info.dli_fname != nullptr) {
        resolve_guest_shim(info.dli_fname, &g_shim);
    }

    g_state.ready.store(true, std::memory_order_release);
}

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]) {
    const int entry_errno = errno;  // 下面的探测会改 errno，回退时还原

    if (pathname == nullptr) {
        errno = EFAULT;
        return -1;
    }
    if (!g_state.ready.load(std::memory_order_acquire)) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    // g_argv 是进程级共享的，抢不到就放弃改写。
    if (g_argv_busy.exchange(true, std::memory_order_acquire)) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    // 成功的 execve 不返回，标志必须在 syscall 之前清。
    auto finish = [](const char *target, char *const final_argv[],
                     char *const final_envp[], int saved_errno) -> int {
        g_argv_busy.store(false, std::memory_order_release);
        errno = saved_errno;
        return exec_final(target, final_argv, final_envp);
    };

    const char *program =
            apply_redirect_into(pathname, g_argv.mapped_program, PATH_MAX);
    const bool program_is_guest = is_virtual_path(program);

    ExecFileInfo info;
    inspect_exec_file(program, info);
    const bool is_script = (info.kind == ExecFileKind::kScript);
    const bool program_is_elf = (info.kind == ExecFileKind::kElf);

    const char *interpreter = nullptr;
    bool interpreter_is_guest = false;
    bool interpreter_is_elf = false;
    if (is_script && info.interpreter[0] != '\0') {
        interpreter = apply_redirect_into(info.interpreter, g_argv.mapped_interpreter,
                                          PATH_MAX);
        interpreter_is_guest = is_virtual_path(interpreter);
        interpreter_is_elf = is_elf_file_fast(interpreter);
    }

    // 解释器或脚本在虚拟树里，内核执行不了，shebang 必须自己展开。
    const bool expand_script =
            is_script && interpreter != nullptr && (program_is_guest || interpreter_is_guest);

    const char *program_to_load = expand_script ? interpreter : program;
    const bool load_is_guest =
            expand_script ? (interpreter_is_guest && interpreter_is_elf)
                          : (program_is_guest && program_is_elf);
    const char *guest_elf = load_is_guest ? program_to_load : nullptr;

    if (argv == nullptr) {
        return finish(program_to_load, nullptr, envp, entry_errno);
    }

    char *const *effective_argv = argv;
    if (expand_script || load_is_guest) {
        if (!build_argv(info, program, interpreter, expand_script, load_is_guest, argv,
                        &program_to_load)) {
            trace_exec_failure("argv-overflow", E2BIG, program_to_load);
            return finish(program_to_load, argv, envp, entry_errno);
        }
        effective_argv = g_argv.final_argv;
    }

    // 访客目标要带 hook 才能看见虚拟路径；虚拟进程 exec 系统程序时，子孙进程没有
    // LD_PRELOAD，只能靠 BOX_VPID 让构造函数重新取回 clientconfig。
    const RedirectSnapshot *snapshot = redirect_snapshot();
    const bool virtual_process =
            snapshot != nullptr && snapshot->internal_prefix[0] != '\0';

    ExecEnvRequest request;
    request.envp = envp;
    request.guest_elf = guest_elf;
    request.inject_guest = program_is_guest || interpreter_is_guest || virtual_process;
    request.shim = &g_shim;

    char *const *effective_envp = build_exec_env(request);
    if (effective_envp == nullptr) {
        if (request.inject_guest) {
            trace_exec_failure("env-overflow", E2BIG, program_to_load);
        }
        effective_envp = envp;
    }

    return finish(program_to_load, effective_argv, effective_envp, entry_errno);
}

}  // namespace box::io
