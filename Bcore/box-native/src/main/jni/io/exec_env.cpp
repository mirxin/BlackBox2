#include <limits.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>

#include "exec_env.h"
#include "exec_util.h"
#include "hide/hide_policy.h"
#include "io_util.h"
#include "redirect.h"
#include "syscall_util.h"

// execve 的环境变量组装。访客程序靠三样东西获得路径虚拟化：BOX_IO_* 配置、
// LD_PRELOAD 里的 shim、LD_LIBRARY_PATH 里的 shim 目录。调用方原有的这两个变量里
// 可能写着访客路径，必须先映射成真实路径再下发。
//
// 所有缓冲放在 .bss 而不是栈上：execve 可能由 vfork 子进程在调用线程的栈上执行。
namespace box::io {
namespace {

constexpr size_t kMaxEnv = 512;
constexpr size_t kEnvCapacity = kMaxEnv - 1;  // 留一格给结尾 nullptr
constexpr size_t kLibraryPathCapacity = 8192;
constexpr size_t kPreloadCapacity = 4096;
// 注入的 BOX_* 与 LD_* 条目上限，用于预留空间判断：
//   BOX_VM_PRELOAD + syscall_hook_env + 4 个 BOX_IO_* + BOX_HIDE_FEATURES
//   + LD_LIBRARY_PATH + LD_PRELOAD，再留一点余量。
constexpr size_t kInjectedEnvEntries = 10;

struct EnvScratch {
    char *final_env[kMaxEnv];
    char ld_library_path[kLibraryPathCapacity];
    char ld_preload[kPreloadCapacity];
    char runpath[4096];
    char item[PATH_MAX];
    char mapped_item[PATH_MAX];
    char directory[PATH_MAX];
    char lib_directory[PATH_MAX];
    char mapped_library_path[kLibraryPathCapacity];
    char mapped_preload[kPreloadCapacity];
    char merged_preload[kPreloadCapacity];
    char ld_library_entry[kLibraryPathCapacity + 32];
    char ld_preload_entry[kPreloadCapacity + 32];
    char box_internal_entry[PATH_MAX + 32];
    char box_external_entry[PATH_MAX + 32];
    char box_user_entry[64];
    char box_host_entry[288];
    char box_hide_entry[64];

    // 列表逐项映射的中转区，避免每次调用都要一段栈空间。
    char list_item[PATH_MAX];
    char list_mapped[PATH_MAX];
};

EnvScratch g_env_scratch{};

bool entry_name_is(const char *entry, size_t name_length, const char *name) {
    const size_t length = strlen(name);
    return name_length == length && memcmp(entry, name, length) == 0;
}

bool name_has_prefix(const char *entry, size_t name_length, const char *prefix) {
    const size_t length = strlen(prefix);
    return name_length >= length && memcmp(entry, prefix, length) == 0;
}

bool is_blank(char value) {
    return value == ':' || value == ' ' || value == '\t' || value == '\n' ||
           value == '\r';
}

// LD_PRELOAD 列表里是否已有某个完整条目（按空白/冒号分隔、条目全等比较）。
// 不能用 strstr：libvmpreload.so 是 libvmpreload.so.bak 的子串。
bool preload_list_has(const char *list, const char *entry) {
    if (list == nullptr || entry == nullptr || entry[0] == '\0') {
        return false;
    }
    const size_t entry_length = strlen(entry);
    const char *cursor = list;
    while (*cursor != '\0') {
        while (is_blank(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_blank(*cursor)) {
            ++cursor;
        }
        const size_t length = static_cast<size_t>(cursor - start);
        if (length == entry_length && memcmp(start, entry, length) == 0) {
            return true;
        }
    }
    return false;
}

// 定长字符串去重追加器（冒号分隔）。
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
        if (count == 0 || contains(item, count)) {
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

// 逐项映射分隔符分隔的路径列表，有任一项被改写时返回 true。
// 条目超长或写满时返回 false：半成品路径表比原表更危险。
bool map_path_list_into(const char *value, char separator, char *out, size_t capacity,
                        const ShimPaths *shim) {
    FixedBuffer writer{out, capacity};
    size_t start = 0;
    bool changed = false;
    while (true) {
        const char *cursor = value + start;
        const char *end = strchr(cursor, separator);
        const size_t length =
                (end != nullptr) ? static_cast<size_t>(end - cursor) : strlen(cursor);

        // 超长条目截断后会变成另一个目录，整表放弃比下发垃圾路径安全。
        if (length >= PATH_MAX) {
            return false;
        }
        char *item = g_env_scratch.list_item;
        memcpy(item, cursor, length);
        item[length] = '\0';

        const char *mapped = item;
        if (length != 0 &&
            !(shim != nullptr && is_shim_directory_path(item, *shim))) {
            mapped = apply_redirect_into(item, g_env_scratch.list_mapped, PATH_MAX);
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

// LD_PRELOAD 允许空白或冒号分隔，改写后统一用空格重新拼接。
bool map_preload_list_into(const char *value, char *out, size_t capacity,
                          const ShimPaths *shim) {
    FixedBuffer writer{out, capacity};
    bool changed = false;
    bool first = true;
    const char *cursor = value;
    while (*cursor != '\0') {
        while (is_blank(*cursor)) {
            ++cursor;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_blank(*cursor)) {
            ++cursor;
        }
        const size_t length = static_cast<size_t>(cursor - start);
        if (length == 0) {
            continue;
        }
        if (length >= PATH_MAX) {
            return false;
        }

        char *item = g_env_scratch.list_item;
        memcpy(item, start, length);
        item[length] = '\0';

        const char *mapped = item;
        if (!(shim != nullptr && is_shim_directory_path(item, *shim))) {
            mapped = apply_redirect_into(item, g_env_scratch.list_mapped, PATH_MAX);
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

// 把访客 ELF 的 DT_RUNPATH 目录并进 LD_LIBRARY_PATH（系统链接器只认这个变量）。
bool append_runpath(ExecEnvRequest const &request, ColonList &list) {
    if (!read_elf_runpath_into(request.guest_elf, g_env_scratch.runpath,
                               sizeof(g_env_scratch.runpath))) {
        return false;
    }
    bool changed = false;
    const char *cursor = g_env_scratch.runpath;
    while (*cursor != '\0' && list.ok) {
        const char *end = strchr(cursor, ':');
        const size_t length =
                (end != nullptr) ? static_cast<size_t>(end - cursor) : strlen(cursor);
        if (length != 0 && length < PATH_MAX) {
            memcpy(g_env_scratch.item, cursor, length);
            g_env_scratch.item[length] = '\0';
            const char *target = apply_redirect_into(g_env_scratch.item,
                                                     g_env_scratch.mapped_item, PATH_MAX);
            if (target != g_env_scratch.item) {
                list.add(target);
                changed = true;
            }
        }
        if (end == nullptr) {
            break;
        }
        cursor = end + 1;
    }
    return changed;
}

// 兜底：程序在 <prefix>/bin 下时库通常在 <prefix>/lib。
bool append_sibling_lib(ExecEnvRequest const &request, ColonList &list) {
    const char *slash = strrchr(request.guest_elf, '/');
    if (slash == nullptr) {
        return false;
    }
    const size_t length = static_cast<size_t>(slash - request.guest_elf);
    if (length + 1 > sizeof(g_env_scratch.directory)) {
        return false;
    }
    memcpy(g_env_scratch.directory, request.guest_elf, length);
    g_env_scratch.directory[length] = '\0';
    if (strcmp(base_name(g_env_scratch.directory), "bin") != 0) {
        return false;
    }

    FixedBuffer writer{g_env_scratch.lib_directory, sizeof(g_env_scratch.lib_directory)};
    writer.append(g_env_scratch.directory);
    writer.append("/../lib");
    struct stat info {};
    if (!writer.ok || sys_fstatat(AT_FDCWD, g_env_scratch.lib_directory, &info, 0) != 0 ||
        !S_ISDIR(info.st_mode)) {
        return false;
    }
    list.add(g_env_scratch.lib_directory);
    return true;
}

}  // namespace

char *const *build_exec_env(const ExecEnvRequest &request) {
    EnvScratch &s = g_env_scratch;

    char (&ld_library_path)[kLibraryPathCapacity] = s.ld_library_path;
    char (&ld_preload)[kPreloadCapacity] = s.ld_preload;
    ld_preload[0] = '\0';

    bool has_ld_library_path = false;
    bool has_ld_preload = false;
    bool env_changed = false;

    ColonList library_list(ld_library_path, sizeof(ld_library_path));

    // RUNPATH 映射后的目录优先。
    if (request.guest_elf != nullptr && append_runpath(request, library_list)) {
        env_changed = true;
    }
    if (request.guest_elf != nullptr && library_list.length == 0 && library_list.ok &&
        append_sibling_lib(request, library_list)) {
        env_changed = true;
    }

    // 调用方已有的 LD_LIBRARY_PATH / LD_PRELOAD 也要整体映射。
    for (size_t i = 0; request.envp != nullptr && request.envp[i] != nullptr; ++i) {
        const char *entry = request.envp[i];
        const char *equals = strchr(entry, '=');
        if (equals == nullptr) {
            continue;
        }
        const size_t name_length = static_cast<size_t>(equals - entry);

        if (entry_name_is(entry, name_length, "LD_LIBRARY_PATH")) {
            const bool changed =
                    map_path_list_into(equals + 1, ':', s.mapped_library_path,
                                       sizeof(s.mapped_library_path), request.shim);
            append_colon_items(library_list,
                               changed ? s.mapped_library_path : equals + 1);
            has_ld_library_path = true;
            env_changed = env_changed || changed;
        } else if (entry_name_is(entry, name_length, "LD_PRELOAD")) {
            const bool changed =
                    map_preload_list_into(equals + 1, s.mapped_preload,
                                          sizeof(s.mapped_preload), request.shim);
            FixedBuffer writer{ld_preload, sizeof(ld_preload)};
            // 未改写时保留调用方的原始写法，避免无谓差异。
            if (!writer.append(changed ? s.mapped_preload : equals + 1)) {
                return nullptr;
            }
            has_ld_preload = true;
            env_changed = env_changed || changed;
        }
    }

    // RUNPATH 目录必须无条件下发：访客自己可能把 LD_LIBRARY_PATH 删掉了。
    if (library_list.length != 0) {
        has_ld_library_path = true;
        env_changed = true;
    }
    if (!library_list.ok) {
        return nullptr;
    }

    // shim 目录追加到 LD_LIBRARY_PATH 末尾：访客自己的库优先。
    if (request.inject_guest && request.shim != nullptr &&
        request.shim->library[0] != '\0') {
        library_list.add(request.shim->directory);
        has_ld_library_path = true;
        if (!library_list.ok) {
            return nullptr;
        }

        if (!preload_list_has(ld_preload, request.shim->library)) {
            FixedBuffer writer{s.merged_preload, sizeof(s.merged_preload)};
            writer.append(ld_preload);
            if (writer.length != 0) {
                writer.append_char(' ');
            }
            writer.append(request.shim->library);
            if (!writer.ok) {
                return nullptr;
            }
            memcpy(ld_preload, s.merged_preload, writer.length + 1);
        }
        has_ld_preload = true;
        env_changed = true;
    }

    if (!env_changed && !request.inject_guest) {
        return nullptr;
    }

    // ---- 组装最终 envp ----
    char *(&final_env)[kMaxEnv] = s.final_env;
    size_t env_count = 0;
    bool overflow = false;

    auto push_env = [&](char *entry) -> bool {
        if (env_count >= kEnvCapacity) {
            overflow = true;
            return false;
        }
        final_env[env_count++] = entry;
        return true;
    };

    // 把当前 hide 策略编码成 BOX_HIDE_FEATURES 追加进 envp。
    //
    // 用十进制位掩码而不是名字列表：访客进程里的 hide_policy 两种都认，但掩码
    // 不会因为版本之间的名字改动而失配；解析失败时访客会退回自己的默认值。
    auto push_hide_features = [&]() {
        char spec[24];
        if (box::hide::hide_environment_spec(spec, sizeof(spec)) == 0) {
            return;
        }
        FixedBuffer writer{s.box_hide_entry, sizeof(s.box_hide_entry)};
        writer.append("BOX_HIDE_FEATURES=");
        writer.append(spec);
        if (writer.ok) {
            push_env(s.box_hide_entry);
        }
    };

    for (size_t i = 0; request.envp != nullptr && request.envp[i] != nullptr; ++i) {
        const char *entry = request.envp[i];
        const char *equals = strchr(entry, '=');
        const size_t name_length =
                equals != nullptr ? static_cast<size_t>(equals - entry) : 0;

        // 这些变量由本模块统一下发，丢掉调用方的旧值。
        //
        // BOX_HIDE_* 也必须丢掉：bionic 的 getenv 取的是第一个匹配项，若调用方
        // 自己传了一个旧的 BOX_HIDE_FEATURES，我们后面追加的新值就会被它盖住。
        if (request.inject_guest && equals != nullptr &&
            (name_has_prefix(entry, name_length, "BOX_IO_") ||
             name_has_prefix(entry, name_length, "BOX_VM_") ||
             name_has_prefix(entry, name_length, "BOX_HIDE_"))) {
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
        if (!push_env(const_cast<char *>(entry))) {
            break;
        }
    }

    if (!overflow && request.inject_guest) {
        const RedirectSnapshot *config = redirect_snapshot();
        if (env_count + kInjectedEnvEntries > kEnvCapacity) {
            overflow = true;
        } else {
            push_env(const_cast<char *>("BOX_VM_PRELOAD=1"));
            if (request.syscall_hook_env != nullptr &&
                request.syscall_hook_env[0] != '\0') {
                push_env(const_cast<char *>(request.syscall_hook_env));
            }
            // hide 策略随 exec 继承：访客进程的 libvmpreload 只靠这个环境变量
            // 恢复宿主选定的隐藏档位，否则会退回自己的默认值，父子两套行为。
            push_hide_features();
            if (config != nullptr) {
                FixedBuffer internal_writer{s.box_internal_entry,
                                            sizeof(s.box_internal_entry)};
                internal_writer.append("BOX_IO_INTERNAL_PREFIX=");
                internal_writer.append(config->internal_prefix);
                if (internal_writer.ok) {
                    push_env(s.box_internal_entry);
                }

                FixedBuffer external_writer{s.box_external_entry,
                                            sizeof(s.box_external_entry)};
                external_writer.append("BOX_IO_EXTERNAL_PREFIX=");
                external_writer.append(config->external_prefix);
                if (external_writer.ok) {
                    push_env(s.box_external_entry);
                }

                FixedBuffer user_writer{s.box_user_entry, sizeof(s.box_user_entry)};
                user_writer.append("BOX_IO_USER_ID=");
                char user_id[16];
                format_decimal(config->user_id, user_id, sizeof(user_id));
                user_writer.append(user_id);
                if (user_writer.ok) {
                    push_env(s.box_user_entry);
                }

                FixedBuffer host_writer{s.box_host_entry, sizeof(s.box_host_entry)};
                host_writer.append("BOX_IO_HOST_PACKAGE=");
                host_writer.append(config->host_package);
                if (host_writer.ok) {
                    push_env(s.box_host_entry);
                }
            }
        }
    }

    if (!overflow && has_ld_library_path) {
        FixedBuffer writer{s.ld_library_entry, sizeof(s.ld_library_entry)};
        writer.append("LD_LIBRARY_PATH=");
        writer.append(ld_library_path);
        if (writer.ok) {
            push_env(s.ld_library_entry);
        } else {
            overflow = true;
        }
    }
    if (!overflow && has_ld_preload) {
        FixedBuffer writer{s.ld_preload_entry, sizeof(s.ld_preload_entry)};
        writer.append("LD_PRELOAD=");
        writer.append(ld_preload);
        if (writer.ok) {
            push_env(s.ld_preload_entry);
        } else {
            overflow = true;
        }
    }

    // env_count 恒 <= kEnvCapacity，这一格一定在数组内。
    final_env[env_count] = nullptr;
    return overflow ? nullptr : final_env;
}

}  // namespace box::io
