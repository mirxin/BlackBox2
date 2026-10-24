#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <atomic>

#include "exec_util.h"
#include "io_hooks.h"
#include "io_state.h"
#include "log.h"
#include "redirect.h"
#include "syscall_util.h"

// exec 重定向。
//
// 为什么必须单独处理 execve：
//   open/stat 等 hook 只影响“当前进程主动读写路径”，而 execve 是把路径交给内核
//   去加载可执行文件，内核不认识虚拟根。访客路径 /data/data/<guest>/... 在磁盘上
//   其实位于 <virtual_root>/data/user/<uid>/<guest>/...，所以不重定向必然 ENOENT。
//   Termux bootstrap 的 second-stage 脚本正是被 execve 直接执行的。
//
// 只 hook execve 就足够了：bionic 中 execv/execvp/execvpe/execl*/fexecve 以及
// posix_spawn 最终都调用 execve 这个符号，Dobby 是 inline hook，函数体内/函数指针
// 的调用都会命中。
//
// 除了路径本身，还有三处内核/链接器提前消费的信息无法被其它 hook 覆盖：
//   1. shebang：内核会 exec 解释器，解释器路径同样需要重定向，必须自己解析并展开；
//   2. ELF DT_RUNPATH/RPATH：动态链接器直接走 syscall 打开依赖库，不经 libc hook，
//      因此要把映射后的库目录通过 LD_LIBRARY_PATH 透传下去（Termux 的 Android 7+
//      环境默认还会主动删掉 LD_LIBRARY_PATH，只能由我们补上）；
//   3. SELinux：targetSdk >= 29 的进程属于 untrusted_app_29+ 域，策略禁止对
//      app_data_file 做 execute_no_trans，直接 execve 虚拟树里的 ELF 会得到
//      EACCES（error=13）。被显式放行的方式是 system_linker_exec：用系统链接器
//      代跑 —— 这正是 bionic 支持的 "linker64 PROGRAM [ARGS...]" 用法。
//
// ★ vfork 安全（关键约束）★
//   Java 的 Runtime.exec / ProcessBuilder，以及 bionic 的 posix_spawn，都在
//   vfork 出来的子进程里调用 execve。这个子进程与父进程的其它线程共享同一份
//   地址空间和堆，直到 exec 成功为止；它甚至共享父进程的栈，只是被挂起等待。
//   因此在这里做任何堆分配（std::string / new / std::vector）、取互斥锁
//   （std::mutex / std::call_once）、dladdr、或带格式化的日志（会 malloc），
//   都会与仍在运行的父进程线程争抢同一份 malloc 状态和锁：
//     - 拿锁：父线程恰好持锁时，整个进程永久死锁在“尚未 exec”的子进程里；
//     - 分配：破坏共享的堆元数据，随后父进程继续运行时会踩内存。
//   实测症状是 errno 被写成垃圾值 0x38358300（943031040），Java 侧报
//   `IOException: Cannot execute ... error=943031040, Exec failed`
//   （Termux bootstrap 第二阶段脚本执行失败）。
//
//   所以本文件遵守：hook 本体只做“原子读快照 + 栈缓冲区 + 裸 syscall”，
//   不分配内存、不取锁、不打日志。所有需要分配的准备（定位 shim、读环境变量、
//   拼接轨迹路径）都在 prepare_exec_hook() 里提前做完，hook 上线后只读。
namespace box::io {
namespace {

// bionic 的 /system/bin/linker64 支持直接调用：linker64 PROGRAM [ARGS-FOR-PROGRAM...]，
// 此时 __libc_shared_globals()->initial_linker_arg_count = 1，程序看到的 argv 正好是
// [PROGRAM, ARGS...]。本库只构建 arm64-v8a，直接使用 64 位链接器。
constexpr char kSystemLinkerPath[] = "/system/bin/linker64";

// argv / envp 的定长上限：宁可放弃改写（回退到原样 exec），也不越界。
constexpr size_t kMaxArgv = 256;
constexpr size_t kMaxEnv = 512;

// LD_LIBRARY_PATH / LD_PRELOAD 的长度上限。
constexpr size_t kLibraryPathCapacity = 8192;
constexpr size_t kPreloadCapacity = 4096;

// 失败轨迹最多写这么多行，避免异常情况下把磁盘写满。
constexpr int kTraceLineLimit = 200;

// 启动时一次性填好、之后只读的状态。
struct ExecState {
    char shim_path[PATH_MAX];
    char shim_dir[PATH_MAX];
    char syscall_hook_env[256];  // BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=...
};

ExecState g_state{};
std::atomic<bool> g_ready{false};

// 失败轨迹：只在需要时打开一次（O_CLOEXEC 保证不会泄漏给访客进程）。
int g_trace_fd = -1;
int g_trace_lines = 0;

// 定长写入器：越界即失败，绝不写穿缓冲区。
struct Writer {
    char *buffer;
    size_t capacity;
    size_t length = 0;
    bool ok = true;

    bool append(const char *text) {
        return text != nullptr && append(text, strlen(text));
    }

    bool append(const char *text, size_t count) {
        if (!ok || buffer == nullptr) {
            ok = false;
            return false;
        }
        if (length + count + 1 > capacity) {
            ok = false;
            return false;
        }
        memcpy(buffer + length, text, count);
        length += count;
        buffer[length] = '\0';
        return true;
    }

    bool append_char(char value) {
        return append(&value, 1);
    }
};

void format_decimal(int value, char *out, size_t capacity) {
    if (out == nullptr || capacity == 0) {
        return;
    }
    if (value < 0) {
        value = 0;
    }
    char digits[16];
    size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value > 0 && count < sizeof(digits));

    size_t written = 0;
    while (count > 0 && written + 1 < capacity) {
        out[written++] = digits[--count];
    }
    out[written] = '\0';
}

// 冒号分隔的路径列表（LD_LIBRARY_PATH），支持去重追加。
struct ColonList {
    char *buffer;
    size_t capacity;
    size_t length = 0;
    bool ok = true;

    ColonList(char *target, size_t size) : buffer(target), capacity(size) {
        if (buffer != nullptr && capacity > 0) {
            buffer[0] = '\0';
        } else {
            ok = false;
        }
    }

    bool contains(const char *item, size_t count) const {
        if (buffer == nullptr) {
            return false;
        }
        size_t start = 0;
        while (start < length) {
            size_t end = start;
            while (end < length && buffer[end] != ':') {
                ++end;
            }
            if (end - start == count && memcmp(buffer + start, item, count) == 0) {
                return true;
            }
            start = end + 1;
        }
        return false;
    }

    bool add(const char *item, size_t count) {
        if (!ok) {
            return false;
        }
        if (count == 0) {
            return true;
        }
        if (contains(item, count)) {
            return true;
        }
        const size_t extra = (length != 0 ? 1 : 0) + count;
        if (length + extra + 1 > capacity) {
            ok = false;
            return false;
        }
        if (length != 0) {
            buffer[length++] = ':';
        }
        memcpy(buffer + length, item, count);
        length += count;
        buffer[length] = '\0';
        return true;
    }

    bool add(const char *item) {
        return item != nullptr && add(item, strlen(item));
    }
};

bool entry_name_is(const char *entry, size_t name_length, const char *name) {
    const size_t length = strlen(name);
    return name_length == length && memcmp(entry, name, length) == 0;
}

bool name_has_prefix(const char *entry, size_t name_length, const char *prefix) {
    const size_t length = strlen(prefix);
    return name_length >= length && memcmp(entry, prefix, length) == 0;
}

// 是否是本进程 shim 自己的目录（APK 的 nativeLibraryDir）。这里绝不能按虚拟根
// 映射，否则后续 exec 的 LD_PRELOAD 会指向不存在的虚拟路径。
bool is_shim_native_path(const char *item) {
    if (item == nullptr) {
        return false;
    }
    const char *dir = g_state.shim_dir;
    const size_t length = strlen(dir);
    if (length == 0) {
        return false;
    }
    if (strncmp(item, dir, length) != 0) {
        return false;
    }
    return item[length] == '\0' || item[length] == '/';
}

// 冒号分隔的路径列表逐项重定向，结果总会被写进 out（映射后可能变长）。
// 有任何一项发生变化时返回 true；writer 溢出时返回 false 且 out 内容不可用。
bool map_path_list_into(const char *value, char separator, char *out, size_t capacity) {
    Writer writer{out, capacity};
    size_t start = 0;
    bool changed = false;
    while (true) {
        const char *cursor = value + start;
        const char *end = strchr(cursor, separator);
        const size_t length = (end != nullptr) ? static_cast<size_t>(end - cursor)
                                               : strlen(cursor);

        char item[PATH_MAX];
        size_t count = length;
        if (count >= sizeof(item)) {
            count = sizeof(item) - 1;
        }
        memcpy(item, cursor, count);
        item[count] = '\0';

        const char *mapped = item;
        char mapped_storage[PATH_MAX];
        if (count != 0 && !is_shim_native_path(item)) {
            mapped = apply_redirect_into(item, mapped_storage, sizeof(mapped_storage));
            if (mapped != item) {
                changed = true;
            }
        }
        writer.append(mapped);

        if (end == nullptr) {
            break;
        }
        writer.append_char(separator);
        start += length + 1;
    }
    return writer.ok && changed;
}

// LD_PRELOAD 允许用空白或冒号分隔，重定向后统一用空格重新拼接。
// 返回“是否有条目被改写”；writer 溢出时返回 false 且 out 不可用。
bool map_preload_list_into(const char *value, char *out, size_t capacity) {
    Writer writer{out, capacity};
    bool changed = false;
    bool first = true;
    const char *cursor = value;
    while (*cursor != '\0') {
        while (*cursor == ':' || *cursor == ' ' || *cursor == '\t' ||
               *cursor == '\n' || *cursor == '\r') {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && *cursor != ':' && *cursor != ' ' &&
               *cursor != '\t' && *cursor != '\n' && *cursor != '\r') {
            ++cursor;
        }
        const size_t length = static_cast<size_t>(cursor - start);
        if (length == 0) {
            continue;
        }

        char item[PATH_MAX];
        size_t count = length;
        if (count >= sizeof(item)) {
            count = sizeof(item) - 1;
        }
        memcpy(item, start, count);
        item[count] = '\0';

        const char *mapped = item;
        char mapped_storage[PATH_MAX];
        if (!is_shim_native_path(item)) {
            mapped = apply_redirect_into(item, mapped_storage, sizeof(mapped_storage));
            if (mapped != item) {
                changed = true;
            }
        }
        if (!first) {
            writer.append_char(' ');
        }
        writer.append(mapped);
        first = false;
    }
    return writer.ok && changed;
}

// 把冒号分隔的列表逐项并入 ColonList。
void append_colon_items(ColonList &list, const char *value) {
    if (value == nullptr) {
        return;
    }
    const char *cursor = value;
    while (*cursor != '\0' && list.ok) {
        const char *end = strchr(cursor, ':');
        const size_t length =
            (end != nullptr) ? static_cast<size_t>(end - cursor) : strlen(cursor);
        if (length != 0) {
            list.add(cursor, length);
        }
        if (end == nullptr) {
            break;
        }
        cursor = end + 1;
    }
}

// 记录一次失败轨迹："pid=.. stage=.. errno=.. path=..\n"。
// 只用 write(2)，不分配内存、不打 log。
void trace_exec_failure(const char *stage, int error, const char *path) {
    if (!g_ready.load(std::memory_order_acquire)) {
        return;
    }
    if (g_trace_lines >= kTraceLineLimit) {
        return;
    }
    if (g_trace_fd < 0) {
        // 路径现场拼：配置可能在本进程里被 JNI 改过，甚至此刻才刚设置完成。
        const RedirectSnapshot *config = redirect_snapshot();
        if (config == nullptr || config->internal_prefix[0] == '\0') {
            return;
        }
        char trace_path[PATH_MAX];
        Writer path_writer{trace_path, sizeof(trace_path)};
        path_writer.append(config->internal_prefix);
        path_writer.append("/exec_trace.log");
        if (!path_writer.ok) {
            return;
        }
        g_trace_fd = sys_open(trace_path,
                              O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (g_trace_fd < 0) {
            return;
        }
    }

    char line[PATH_MAX + 160];
    Writer writer{line, sizeof(line)};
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
        const ssize_t ignored = write(g_trace_fd, line, writer.length);
        (void) ignored;
        ++g_trace_lines;
    }
}

// 统一的下发入口：永远走裸 syscall，绕开 Dobby trampoline。
// （trampoline 里的 g_execve 在 hook 刚发布时存在读到空指针的窗口，而且短函数
//  打洞失败时 trampoline 也可能不可用；裸 syscall 没有这些问题。）
int exec_final(const char *path, char *const argv[], char *const envp[]) {
    errno = 0;
    sys_execve(path, argv, envp);
    const int error = errno;
    trace_exec_failure("execve", error, path);
    errno = error;
    return -1;
}

}  // namespace

void prepare_exec_hook() {
    if (g_ready.load(std::memory_order_acquire)) {
        return;
    }

    // 先发布一份完整的重定向快照，保证 hook 上线后读到的是完整配置。
    refresh_redirect_snapshot();

    // shim 与本库同目录（APK 的 nativeLibraryDir）：dladdr 定位自身，拼出
    // libvmpreload.so 并确认它真实存在，避免注入一个坏掉的 LD_PRELOAD。
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&hooked_execve), &info) != 0 &&
        info.dli_fname != nullptr) {
        const char *slash = strrchr(info.dli_fname, '/');
        if (slash != nullptr) {
            const size_t dir_length = static_cast<size_t>(slash - info.dli_fname);
            if (dir_length + 1 < sizeof(g_state.shim_dir)) {
                memcpy(g_state.shim_dir, info.dli_fname, dir_length);
                g_state.shim_dir[dir_length] = '\0';

                Writer path_writer{g_state.shim_path, sizeof(g_state.shim_path)};
                if (path_writer.append(g_state.shim_dir) &&
                    path_writer.append("/libvmpreload.so")) {
                    const int fd = sys_open(g_state.shim_path, O_RDONLY | O_CLOEXEC, 0);
                    if (fd >= 0) {
                        close(fd);
                    } else {
                        LOGW("guest shim not found at %s; guest processes will not be redirected",
                             g_state.shim_path);
                        g_state.shim_path[0] = '\0';
                    }
                }
            }
        }
    }

    // syscall hook 的全局开关随进程继承：这里提前读一次，之后不再 getenv。
    const char *hook_switch = getenv("BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK");
    if (hook_switch != nullptr && hook_switch[0] != '\0') {
        Writer switch_writer{g_state.syscall_hook_env,
                             sizeof(g_state.syscall_hook_env)};
        switch_writer.append("BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK=");
        switch_writer.append(hook_switch);
    }

    g_ready.store(true, std::memory_order_release);
}

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]) {
    // 进入时先保存 errno：下面的探测会改写它，而失败回退必须让调用方看到
    // 内核给出的真实错误码。
    const int entry_errno = errno;

    if (pathname == nullptr) {
        errno = EFAULT;
        return -1;
    }
    if (!g_ready.load(std::memory_order_acquire)) {
        errno = entry_errno;
        return sys_execve(pathname, argv, envp);
    }

    // ---- 1. 程序路径重定向 ----
    char mapped_program[PATH_MAX];
    const char *program =
        apply_redirect_into(pathname, mapped_program, sizeof(mapped_program));
    const bool program_is_guest = (program != pathname) || is_virtual_path_fast(program);

    // ---- 2. shebang 解释器重定向 ----
    ExecFileInfo info;
    inspect_exec_file(program, info);
    const bool is_script = (info.kind == ExecFileKind::kScript);
    const bool program_is_elf = (info.kind == ExecFileKind::kElf);

    char mapped_interpreter[PATH_MAX];
    const char *interpreter = nullptr;
    bool interpreter_is_guest = false;
    bool interpreter_is_elf = false;
    if (is_script && info.interpreter[0] != '\0') {
        interpreter = apply_redirect_into(info.interpreter, mapped_interpreter,
                                          sizeof(mapped_interpreter));
        interpreter_is_guest =
            (interpreter != info.interpreter) || is_virtual_path_fast(info.interpreter);
        interpreter_is_elf = is_elf_file_fast(interpreter);
    }

    // 脚本本身或解释器只要有一个是访客路径，就必须自己展开 shebang：
    //   - 解释器是访客路径：内核无法 exec 它；
    //   - 脚本是访客路径：避免让内核去 exec 虚拟树里的脚本文件（同样会被 SELinux 拦）。
    const bool expand_script = is_script && interpreter != nullptr &&
                               (program_is_guest || interpreter_is_guest);

    // 真正会被加载的文件，以及它是否是虚拟树里的 ELF（需要系统链接器代跑）。
    // 只有真正的 ELF 才用链接器；无 shebang 的普通脚本保持内核原语义（ENOEXEC），
    // 让 bionic 的 shell fallback 接手。
    const char *program_to_load = expand_script ? interpreter : program;
    const bool load_is_guest =
        expand_script ? (interpreter_is_guest && interpreter_is_elf)
                      : (program_is_guest && program_is_elf);
    // 包装成系统链接器之前先记住访客 ELF 本身，RUNPATH 要从它里面读。
    const char *guest_elf = load_is_guest ? program_to_load : nullptr;

    // argv 为空时保持内核原语义（EFAULT），不做任何包装。
    if (argv == nullptr) {
        errno = entry_errno;
        return exec_final(program_to_load, nullptr, envp);
    }

    // ---- 3. argv 展开 + 必要时用系统链接器包装 ----
    char *final_argv[kMaxArgv];
    const char *argv_source[kMaxArgv];
    size_t argc = 0;
    bool argv_ready = false;
    const bool rewrite_argv = expand_script || load_is_guest;

    if (rewrite_argv) {
        bool overflow = false;
        if (expand_script) {
            // 等价于内核的 shebang 展开：argv = [interp, (arg), script, argv[1..]]。
            argv_source[argc++] = interpreter;
            if (info.argument[0] != '\0') {
                argv_source[argc++] = info.argument;
            }
            argv_source[argc++] = program;
        } else {
            // 直接执行的访客 ELF：argv[0] 必须是映射后的真实路径，
            // 因为系统链接器用 argv[1] 作为要加载的程序（程序看到的 argv[0] 即该值）。
            argv_source[argc++] = program_to_load;
        }
        for (size_t i = 1; argv[i] != nullptr; ++i) {
            if (argc + 2 >= kMaxArgv) {
                overflow = true;
                break;
            }
            argv_source[argc++] = argv[i];
        }

        if (!overflow && load_is_guest) {
            if (argc + 2 >= kMaxArgv) {
                overflow = true;
            } else {
                memmove(argv_source + 1, argv_source, argc * sizeof(argv_source[0]));
                argv_source[0] = kSystemLinkerPath;
                ++argc;
                program_to_load = kSystemLinkerPath;
            }
        }

        if (overflow) {
            trace_exec_failure("argv-overflow", E2BIG, program_to_load);
            errno = entry_errno;
            return exec_final(program_to_load, argv, envp);
        }

        for (size_t i = 0; i < argc; ++i) {
            final_argv[i] = const_cast<char *>(argv_source[i]);
        }
        final_argv[argc] = nullptr;
        argv_ready = true;
    }
    char *const *effective_argv = argv_ready ? final_argv : argv;

    // ---- 4/5. 环境变量重定向 ----
    // 只要这次 exec 涉及访客路径，就把 libvmpreload.so 注入 LD_PRELOAD，并把重定向
    // 配置通过 BOX_IO_* 传下去；否则 guest 原生进程（bash/coreutils/...）没有任何
    // 路径 hook，会直接看到 /data/data/com.termux/... 而失败。
    const bool inject_guest_env = program_is_guest || interpreter_is_guest;

    char ld_library_path[kLibraryPathCapacity];
    char ld_preload[kPreloadCapacity];
    ld_preload[0] = '\0';
    bool has_ld_library_path = false;
    bool has_ld_preload = false;
    bool env_changed = false;
    bool env_usable = true;

    // RUNPATH 映射后的目录优先：系统链接器只认 LD_LIBRARY_PATH，不会看虚拟根。
    ColonList library_list(ld_library_path, sizeof(ld_library_path));
    if (guest_elf != nullptr) {
        char runpath[4096];
        if (read_elf_runpath_into(guest_elf, runpath, sizeof(runpath)) > 0) {
            const char *cursor = runpath;
            while (*cursor != '\0' && library_list.ok) {
                const char *end = strchr(cursor, ':');
                const size_t length =
                    (end != nullptr) ? static_cast<size_t>(end - cursor) : strlen(cursor);
                if (length != 0 && length < PATH_MAX) {
                    char item[PATH_MAX];
                    memcpy(item, cursor, length);
                    item[length] = '\0';
                    char mapped[PATH_MAX];
                    const char *target =
                        apply_redirect_into(item, mapped, sizeof(mapped));
                    if (target != item) {
                        library_list.add(target);
                        env_changed = true;
                    }
                }
                if (end == nullptr) {
                    break;
                }
                cursor = end + 1;
            }
        }
    }

    // 调用方已有的 LD_LIBRARY_PATH / LD_PRELOAD 同样要整体映射一遍。
    for (size_t i = 0; envp != nullptr && envp[i] != nullptr; ++i) {
        const char *entry = envp[i];
        const char *equals = strchr(entry, '=');
        if (equals == nullptr) {
            continue;
        }
        const size_t name_length = static_cast<size_t>(equals - entry);

        if (entry_name_is(entry, name_length, "LD_LIBRARY_PATH")) {
            char mapped[kLibraryPathCapacity];
            const bool changed =
                map_path_list_into(equals + 1, ':', mapped, sizeof(mapped));
            append_colon_items(library_list, changed ? mapped : equals + 1);
            has_ld_library_path = true;
            if (changed) {
                env_changed = true;
            }
        } else if (entry_name_is(entry, name_length, "LD_PRELOAD")) {
            char mapped[kPreloadCapacity];
            const bool changed =
                map_preload_list_into(equals + 1, mapped, sizeof(mapped));
            Writer preload_writer{ld_preload, sizeof(ld_preload)};
            // 未改写时保留调用方的原始写法（空白/冒号混排），避免无谓的差异。
            preload_writer.append(changed ? mapped : equals + 1);
            if (!preload_writer.ok) {
                env_usable = false;
            }
            has_ld_preload = true;
            if (changed) {
                env_changed = true;
            }
        }
    }

    if (!library_list.ok) {
        env_usable = false;
    }

    // shim 自身与它的 libc++_shared 兜底：目录追加到 LD_LIBRARY_PATH 末尾，
    // guest 的 $PREFIX/lib 优先，避免 host 版 libc++ 抢先生效。
    if (inject_guest_env && g_state.shim_path[0] != '\0' && env_usable) {
        library_list.add(g_state.shim_dir);
        has_ld_library_path = true;
        if (!library_list.ok) {
            env_usable = false;
        }

        // LD_PRELOAD 里同样要带上 shim；已经带了就不重复。
        if (strstr(ld_preload, g_state.shim_path) == nullptr) {
            Writer preload_writer{ld_preload, sizeof(ld_preload)};
            preload_writer.length = strlen(ld_preload);
            if (preload_writer.length != 0) {
                preload_writer.append_char(' ');
            }
            preload_writer.append(g_state.shim_path);
            if (!preload_writer.ok) {
                env_usable = false;
            }
        }
        has_ld_preload = true;
        env_changed = true;
    }

    // ---- 6. 组装最终 envp ----
    char *final_env[kMaxEnv];
    size_t env_count = 0;
    bool env_overflow = false;

    char ld_library_entry[kLibraryPathCapacity + 32];
    char ld_preload_entry[kPreloadCapacity + 32];
    char box_internal_entry[PATH_MAX + 32];
    char box_external_entry[PATH_MAX + 32];
    char box_user_entry[64];
    char box_host_entry[256 + 32];

    for (size_t i = 0; envp != nullptr && envp[i] != nullptr; ++i) {
        const char *entry = envp[i];
        const char *equals = strchr(entry, '=');
        const size_t name_length =
            equals != nullptr ? static_cast<size_t>(equals - entry) : 0;

        // 这些变量由本函数统一下发，丢弃调用方可能残留的旧值。
        if (inject_guest_env && equals != nullptr &&
            (name_has_prefix(entry, name_length, "BOX_IO_") ||
             name_has_prefix(entry, name_length, "BOX_VM_"))) {
            continue;
        }
        if (equals != nullptr && has_ld_library_path &&
            entry_name_is(entry, name_length, "LD_LIBRARY_PATH")) {
            continue;
        }
        if (equals != nullptr && has_ld_preload &&
            entry_name_is(entry, name_length, "LD_PRELOAD")) {
            continue;
        }
        if (env_count + 1 >= kMaxEnv) {
            env_overflow = true;
            break;
        }
        final_env[env_count++] = const_cast<char *>(entry);
    }

    if (!env_overflow && inject_guest_env) {
        const RedirectSnapshot *config = redirect_snapshot();
        if (env_count + 6 >= kMaxEnv) {
            env_overflow = true;
        } else {
            final_env[env_count++] = const_cast<char *>("BOX_VM_PRELOAD=1");
            if (g_state.syscall_hook_env[0] != '\0') {
                final_env[env_count++] = g_state.syscall_hook_env;
            }
            if (config != nullptr) {
                Writer internal_writer{box_internal_entry, sizeof(box_internal_entry)};
                internal_writer.append("BOX_IO_INTERNAL_PREFIX=");
                internal_writer.append(config->internal_prefix);
                if (internal_writer.ok) {
                    final_env[env_count++] = box_internal_entry;
                }

                Writer external_writer{box_external_entry, sizeof(box_external_entry)};
                external_writer.append("BOX_IO_EXTERNAL_PREFIX=");
                external_writer.append(config->external_prefix);
                if (external_writer.ok) {
                    final_env[env_count++] = box_external_entry;
                }

                Writer user_writer{box_user_entry, sizeof(box_user_entry)};
                user_writer.append("BOX_IO_USER_ID=");
                char user_id[16];
                format_decimal(config->user_id, user_id, sizeof(user_id));
                user_writer.append(user_id);
                if (user_writer.ok) {
                    final_env[env_count++] = box_user_entry;
                }

                Writer host_writer{box_host_entry, sizeof(box_host_entry)};
                host_writer.append("BOX_IO_HOST_PACKAGE=");
                host_writer.append(config->host_package);
                if (host_writer.ok) {
                    final_env[env_count++] = box_host_entry;
                }
            }
        }
    }

    if (!env_overflow && has_ld_library_path) {
        Writer writer{ld_library_entry, sizeof(ld_library_entry)};
        writer.append("LD_LIBRARY_PATH=");
        writer.append(ld_library_path);
        if (writer.ok) {
            final_env[env_count++] = ld_library_entry;
        } else {
            env_overflow = true;
        }
    }
    if (!env_overflow && has_ld_preload) {
        Writer writer{ld_preload_entry, sizeof(ld_preload_entry)};
        writer.append("LD_PRELOAD=");
        writer.append(ld_preload);
        if (writer.ok) {
            final_env[env_count++] = ld_preload_entry;
        } else {
            env_overflow = true;
        }
    }

    char *const *effective_envp = envp;
    if (env_changed || inject_guest_env) {
        if (env_overflow || !env_usable) {
            trace_exec_failure("env-overflow", E2BIG, program_to_load);
            errno = entry_errno;
            return exec_final(program_to_load, effective_argv, envp);
        }
        final_env[env_count] = nullptr;
        effective_envp = final_env;
    }

    // ---- 7. 下发 ----
    errno = entry_errno;
    return exec_final(program_to_load, effective_argv, effective_envp);
}

}  // namespace box::io
