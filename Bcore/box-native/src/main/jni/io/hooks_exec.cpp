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

// execve hook：把访客路径翻译成真实路径后交给内核。
//
// 内核不认识虚拟根，且三处信息在进入 libc 之前就被消费，必须在这里补齐：shebang
// 解释器路径；DT_RUNPATH/RPATH（链接器直接走 syscall 找库）；访客 ELF 受 SELinux 限制
// 不能 execute，改用 /system/bin/linker64 代跑。
//
// execve 常在 vfork 子进程里执行，因此只用原子读快照、.bss 缓冲和裸 syscall；需要
// 分配的准备工作都在 prepare_exec_hook() 里完成。
namespace box::io {
namespace {

// bionic 的 linker64 支持直接调用：linker64 PROGRAM [ARGS...]。本库只构建
// arm64-v8a，固定用 64 位链接器。
constexpr char kSystemLinkerPath[] = "/system/bin/linker64";

// argv 定长上限：宁可放弃改写（回退原样 exec）也不越界。
constexpr size_t kMaxArgv = 256;

// 失败轨迹最多写这么多行，避免异常情况下写满磁盘。
constexpr int kTraceLineLimit = 200;

struct ExecState {
    char syscall_hook_env[256];
    // 由初始化线程发布，execve 可能在任何线程上读，必须原子。
    std::atomic<bool> ready{false};
};

ExecState g_state{};
ShimPaths g_shim{};

// argv 展开工作区：放 .bss 而非栈，execve 可能跑在很小的线程栈上。进程内共享，用
// g_argv_busy 单飞，并发 exec 时放弃改写。
struct ArgvScratch {
    char *final_argv[kMaxArgv];
    const char *source[kMaxArgv];
    char mapped_program[PATH_MAX];
    char mapped_interpreter[PATH_MAX];
};

ArgvScratch g_argv{};
std::atomic<bool> g_argv_busy{false};

// 失败轨迹的 fd 与已写行数：execve 可能在任何线程上失败，必须是原子的。
std::atomic<int> g_trace_fd{-1};
std::atomic<int> g_trace_lines{0};

// 记录一次失败："pid=.. stage=.. errno=.. path=.."。只用 write(2)，不分配内存。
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
        // 线程局部缓冲：调用方栈可能只剩几 KB，而并发失败线程不能互相写花。
        thread_local char trace_path[PATH_MAX];
        FixedBuffer path_writer{trace_path, sizeof(trace_path)};
        path_writer.append(config->internal_prefix);
        path_writer.append("/exec_trace.log");
        if (!path_writer.ok) {
            return;
        }
        trace_fd = sys_open(trace_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (trace_fd < 0) {
            // 记下失败，免得每次 exec 失败都重新 open。
            g_trace_fd.store(trace_fd, std::memory_order_release);
            return;
        }
        // 两个线程同时到这里时只保留先发布的 fd，后者的立刻关掉，否则持续泄漏。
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

// 最终下发一律走裸 syscall：trampoline 在安装窗口内可能为空。
int exec_final(const char *path, char *const argv[], char *const envp[]) {
    errno = 0;
    sys_execve(path, argv, envp);
    const int error = errno;
    trace_exec_failure("execve", error, path);
    errno = error;
    return -1;
}

// 组装 shebang 展开/链接器包装后的 argv。返回 false 表示超出上限，调用方回退原 argv。
bool build_argv(const ExecFileInfo &info, const char *program,
                const char *interpreter, bool expand_script, bool load_is_guest,
                char *const argv[], const char **program_to_load) {
    const char *(&source)[kMaxArgv] = g_argv.source;
    size_t argc = 0;

    if (expand_script) {
        // 等价于内核的 shebang 展开：argv = [interp, (arg), script, argv[1..]]。
        source[argc++] = interpreter;
        if (info.argument[0] != '\0') {
            source[argc++] = info.argument;
        }
        source[argc++] = program;
    } else {
        // 直接执行的访客 ELF：argv[0] 由链接器当作要加载的程序。
        source[argc++] = *program_to_load;
    }

    for (size_t i = 1; argv[i] != nullptr; ++i) {
        if (argc + 2 >= kMaxArgv) {
            return false;
        }
        source[argc++] = argv[i];
    }

    // 访客 ELF 前面插入系统链接器，程序看到的 argv 仍是 [PROGRAM, ARGS...]。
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

    // 先发布完整快照，保证 hook 上线后读到的是完整配置。
    refresh_redirect_snapshot();

    // dladdr 拿到本库自身路径：实体库直接用，APK 内路径则解包到私有目录。
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&hooked_execve), &info) != 0 &&
        info.dli_fname != nullptr) {
        resolve_guest_shim(info.dli_fname, &g_shim);
    }

    // syscall hook 开关随进程继承，提前读一次，之后不再 getenv。
    const char *hook_switch = getenv("BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK");
    if (hook_switch != nullptr && hook_switch[0] != '\0') {
        FixedBuffer writer{g_state.syscall_hook_env, sizeof(g_state.syscall_hook_env)};
        writer.append("BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=");
        writer.append(hook_switch);
    }

    g_state.ready.store(true, std::memory_order_release);
}

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]) {
    // 下面的探测会改写 errno，失败回退必须让调用方看到内核的真实错误。
    const int entry_errno = errno;

    if (pathname == nullptr) {
        errno = EFAULT;
        return -1;
    }
    if (!g_state.ready.load(std::memory_order_acquire)) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    // 工作区被占用时退回原样 execve，不踩坏对方的 argv/env。
    if (g_argv_busy.exchange(true, std::memory_order_acquire)) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    // 成功的 execve 不会返回，所以标志必须在 syscall 之前清掉。
    auto finish = [](const char *target, char *const final_argv[],
                     char *const final_envp[], int saved_errno) -> int {
        g_argv_busy.store(false, std::memory_order_release);
        errno = saved_errno;
        return exec_final(target, final_argv, final_envp);
    };

    // 1. 程序路径与 shebang 解释器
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

    // 脚本或解释器任一是访客路径就必须自行展开 shebang：内核无法 exec 虚拟路径下的
    // 解释器，且会被 SELinux 拦住虚拟路径下的脚本。
    const bool expand_script =
            is_script && interpreter != nullptr && (program_is_guest || interpreter_is_guest);

    // 真正被加载的文件，以及它是否是虚拟树里的 ELF（需要系统链接器代跑）。
    const char *program_to_load = expand_script ? interpreter : program;
    const bool load_is_guest =
            expand_script ? (interpreter_is_guest && interpreter_is_elf)
                          : (program_is_guest && program_is_elf);
    // 链接器包装前先记住访客 ELF 本身，RUNPATH 要从它里面读。
    const char *guest_elf = load_is_guest ? program_to_load : nullptr;

    // argv 为空时保持内核原语义（EFAULT），不做包装。
    if (argv == nullptr) {
        return finish(program_to_load, nullptr, envp, entry_errno);
    }

    // 2. argv 展开
    char *const *effective_argv = argv;
    if (expand_script || load_is_guest) {
        if (!build_argv(info, program, interpreter, expand_script, load_is_guest, argv,
                        &program_to_load)) {
            trace_exec_failure("argv-overflow", E2BIG, program_to_load);
            return finish(program_to_load, argv, envp, entry_errno);
        }
        effective_argv = g_argv.final_argv;
    }

    // 3. 环境变量：注入 shim 与 BOX_IO_*。
    //
    // 触发条件有两条，缺一不可：
    //   a) 要执行的东西在访客路径下（program_is_guest / interpreter_is_guest）：
    //      这种进程必须带 hook，否则会直接看到虚拟路径而失败；
    //   b) 本进程自己就是虚拟进程（redirect 快照里有 internal_prefix）。
    //
    // (b) 是后加的，对应「vmpreload 要覆盖 vapp 的所有子孙」这条需求：
    // 虚拟应用是由 zygote fork 出来的，它的环境里**没有** LD_PRELOAD（本库是被
    // System.loadLibrary 通过 DT_NEEDED 拉进来的），所以它 exec 出来的系统程序
    // （sh / logcat / grep / toybox……）路径不在虚拟树里，(a) 不会成立 ——
    // 于是这些进程拿不到 hook，既不会被重定向，也注册不到宿主（正是真机上
    // 「只显示了 4 个进程」的另一半原因）。
    // 虚拟进程的子孙一律视为同一条链上的进程：继承 BOX_IO_*、继承 BOX_VM_PRELOAD，
    // 于是 exec 之后构造函数会重新跑一遍模块、由 link 的 socket 通道重新注册。
    const RedirectSnapshot *snapshot = redirect_snapshot();
    const bool virtual_process =
            snapshot != nullptr && snapshot->internal_prefix[0] != '\0';

    ExecEnvRequest request;
    request.envp = envp;
    request.guest_elf = guest_elf;
    request.syscall_hook_env = g_state.syscall_hook_env;
    request.inject_guest = program_is_guest || interpreter_is_guest || virtual_process;
    request.shim = &g_shim;

    char *const *effective_envp = build_exec_env(request);
    if (effective_envp == nullptr) {
        if (request.inject_guest) {
            // 注入失败通常是表溢出：沿用原 envp 至少能跑，但要留下轨迹。
            trace_exec_failure("env-overflow", E2BIG, program_to_load);
        }
        effective_envp = envp;
    }

    return finish(program_to_load, effective_argv, effective_envp, entry_errno);
}

}  // namespace box::io
