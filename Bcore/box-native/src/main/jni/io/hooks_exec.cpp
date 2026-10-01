#include <errno.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

#include "exec_util.h"
#include "io_hooks.h"
#include "io_state.h"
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
namespace box::io {
namespace {

// bionic 的 /system/bin/linker64 支持直接调用：linker64 PROGRAM [ARGS-FOR-PROGRAM...]，
// 此时 __libc_shared_globals()->initial_linker_arg_count = 1，程序看到的 argv 正好是
// [PROGRAM, ARGS...]。本库只构建 arm64-v8a，直接使用 64 位链接器。
constexpr char kSystemLinkerPath[] = "/system/bin/linker64";

// 冒号分隔的路径列表逐项重定向。发生变化时写入 mapped 并返回 true。
bool map_path_list(const std::string &value, char separator, std::string &mapped) {
    std::string result;
    size_t start = 0;
    bool changed = false;
    while (true) {
        const size_t end = value.find(separator, start);
        const std::string item = (end == std::string::npos)
                                     ? value.substr(start)
                                     : value.substr(start, end - start);
        if (item.empty()) {
            result += item;
        } else {
            std::string storage;
            const char *redirected = apply_redirect(item.c_str(), storage);
            result += redirected;
            if (item != redirected) {
                changed = true;
            }
        }
        if (end == std::string::npos) {
            break;
        }
        result.push_back(separator);
        start = end + 1;
    }
    if (changed) {
        mapped = std::move(result);
    }
    return changed;
}

// LD_PRELOAD 允许用空白或冒号分隔，重定向后统一用空格重新拼接。
bool map_preload_list(const std::string &value, std::string &mapped) {
    std::vector<std::string> items;
    std::string current;
    for (const char ch : value) {
        if (ch == ':' || ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r') {
            if (!current.empty()) {
                items.push_back(std::move(current));
                current.clear();
            }
        } else {
            current.push_back(ch);
        }
    }
    if (!current.empty()) {
        items.push_back(std::move(current));
    }

    bool changed = false;
    std::string result;
    for (const std::string &item : items) {
        std::string storage;
        const char *redirected = apply_redirect(item.c_str(), storage);
        if (!result.empty()) {
            result.push_back(' ');
        }
        result += redirected;
        if (item != redirected) {
            changed = true;
        }
    }
    if (changed) {
        mapped = std::move(result);
    }
    return changed;
}

std::string join_colon(const std::vector<std::string> &items) {
    std::string result;
    for (const std::string &item : items) {
        if (item.empty()) {
            continue;
        }
        if (!result.empty()) {
            result.push_back(':');
        }
        result += item;
    }
    return result;
}

// 按顺序追加冒号分隔的条目，跳过重复项（RUNPATH 往往与已有 LD_LIBRARY_PATH 重合）。
void append_colon_list_unique(const std::string &value, std::vector<std::string> &out) {
    size_t start = 0;
    while (true) {
        const size_t end = value.find(':', start);
        const std::string item = (end == std::string::npos)
                                     ? value.substr(start)
                                     : value.substr(start, end - start);
        if (!item.empty() &&
            std::find(out.begin(), out.end(), item) == out.end()) {
            out.push_back(item);
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
}

void publish_env(const std::vector<std::string> &store, std::vector<char *> &view) {
    view.reserve(store.size() + 1);
    for (const std::string &item : store) {
        view.push_back(const_cast<char *>(item.c_str()));
    }
    view.push_back(nullptr);
}

}  // namespace

int hooked_execve(const char *pathname, char *const argv[], char *const envp[]) {
    // ---- 1. 程序路径重定向 ----
    std::string program_storage;
    const char *program = apply_redirect(pathname, program_storage);
    const bool program_is_guest = (program != pathname) || is_virtual_path(program);

    // ---- 2. shebang 解释器重定向 ----
    std::string interpreter_guest;
    std::string interpreter_argument;
    const ExecFileKind kind =
        classify_exec_file(program, interpreter_guest, interpreter_argument);
    const bool is_script = (kind == ExecFileKind::kScript);
    const bool program_is_elf = (kind == ExecFileKind::kElf);

    std::string interpreter_storage;
    const char *interpreter = nullptr;
    bool interpreter_is_guest = false;
    bool interpreter_is_elf = false;
    if (is_script && !interpreter_guest.empty()) {
        interpreter = apply_redirect(interpreter_guest.c_str(), interpreter_storage);
        interpreter_is_guest = (interpreter != interpreter_guest.c_str()) ||
                               is_virtual_path(interpreter_guest.c_str());
        interpreter_is_elf = is_elf_file(interpreter);
    }

    // 脚本本身或解释器只要有一个是访客路径，就必须自己展开 shebang：
    //   - 解释器是访客路径：内核无法 exec 它；
    //   - 脚本是访客路径：避免让内核去 exec 虚拟树里的脚本文件（同样会被 SELinux 拦）。
    const bool expand_script =
        is_script && interpreter != nullptr && (program_is_guest || interpreter_is_guest);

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
        if (auto original = g_execve.get()) {
            return original(program_to_load, argv, envp);
        }
        return sys_execve(program_to_load, argv, envp);
    }

    // ---- 3. argv 展开 + 必要时用系统链接器包装 ----
    std::vector<std::string> argv_store;
    std::vector<char *> argv_view;
    char *const *final_argv = argv;

    if (expand_script || load_is_guest) {
        if (expand_script) {
            // 等价于内核的 shebang 展开：argv = [interp, (arg), script, argv[1..]]。
            argv_store.push_back(interpreter);
            if (!interpreter_argument.empty()) {
                argv_store.push_back(interpreter_argument);
            }
            argv_store.push_back(program);
            for (size_t i = 1; argv[i] != nullptr; ++i) {
                argv_store.push_back(argv[i]);
            }
        } else {
            // 直接执行的访客 ELF：argv[0] 必须是映射后的真实路径，
            // 因为系统链接器用 argv[1] 作为要加载的程序（程序看到的 argv[0] 即该值）。
            argv_store.push_back(program_to_load);
            for (size_t i = 1; argv[i] != nullptr; ++i) {
                argv_store.push_back(argv[i]);
            }
        }

        if (load_is_guest) {
            std::vector<std::string> wrapped;
            wrapped.reserve(argv_store.size() + 1);
            wrapped.push_back(kSystemLinkerPath);
            wrapped.insert(wrapped.end(), argv_store.begin(), argv_store.end());
            argv_store = std::move(wrapped);
            program_to_load = kSystemLinkerPath;
        }

        argv_view.reserve(argv_store.size() + 1);
        for (const std::string &item : argv_store) {
            argv_view.push_back(const_cast<char *>(item.c_str()));
        }
        argv_view.push_back(nullptr);
        final_argv = argv_view.data();
    }

    // ---- 4. 计算需要透传给链接器的映射后 RUNPATH ----
    //    系统解释器不需要访客库；访客 ELF 才需要。
    std::vector<std::string> mapped_lib_dirs;
    if (guest_elf != nullptr) {
        std::vector<std::string> runpaths;
        if (read_elf_runpath(guest_elf, runpaths)) {
            for (const std::string &runpath : runpaths) {
                std::string storage;
                const char *redirected = apply_redirect(runpath.c_str(), storage);
                if (redirected != runpath.c_str()) {
                    mapped_lib_dirs.push_back(redirected);  // 复制，storage 仅本轮有效
                }
            }
        }
    }

    // ---- 5. 环境变量重定向 ----
    std::vector<std::string> env_storage;
    std::vector<char *> env_view;
    char *const *final_envp = envp;

    if (envp != nullptr) {
        std::string ld_library_path;
        bool has_ld_library_path = false;
        bool env_changed = false;

        for (size_t i = 0; envp[i] != nullptr; ++i) {
            const char *entry = envp[i];
            const char *equals = strchr(entry, '=');
            if (equals == nullptr) {
                env_storage.push_back(entry);
                continue;
            }

            const std::string name(entry, static_cast<size_t>(equals - entry));
            std::string value(equals + 1);
            if (name == "LD_LIBRARY_PATH") {
                has_ld_library_path = true;
                std::string mapped;
                if (map_path_list(value, ':', mapped)) {
                    value = std::move(mapped);
                    env_changed = true;
                }
                ld_library_path = std::move(value);
            } else if (name == "LD_PRELOAD") {
                std::string mapped;
                if (map_preload_list(value, mapped)) {
                    value = std::move(mapped);
                    env_changed = true;
                }
                env_storage.push_back(name + "=" + value);
            } else {
                env_storage.push_back(entry);
            }
        }

        if (!mapped_lib_dirs.empty()) {
            std::vector<std::string> combined = mapped_lib_dirs;
            if (!ld_library_path.empty()) {
                append_colon_list_unique(ld_library_path, combined);
            }
            ld_library_path = join_colon(combined);
            has_ld_library_path = true;
            env_changed = true;
        }

        if (has_ld_library_path) {
            env_storage.push_back("LD_LIBRARY_PATH=" + ld_library_path);
        }

        if (env_changed) {
            publish_env(env_storage, env_view);
            final_envp = env_view.data();
        }
    } else if (!mapped_lib_dirs.empty()) {
        env_storage.push_back("LD_LIBRARY_PATH=" + join_colon(mapped_lib_dirs));
        env_view.push_back(const_cast<char *>(env_storage[0].c_str()));
        env_view.push_back(nullptr);
        final_envp = env_view.data();
    }

    // ---- 6. 下发 ----
    if (auto original = g_execve.get()) {
        return original(program_to_load, final_argv, final_envp);
    }
    return sys_execve(program_to_load, final_argv, final_envp);
}

}  // namespace box::io
