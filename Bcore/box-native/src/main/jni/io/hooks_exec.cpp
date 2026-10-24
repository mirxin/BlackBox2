#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <cstdint>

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

// ---------------------------------------------------------------------------
// shim 物化
//
// 本 APK 使用 AGP 默认的 useLegacyPackaging=false（等价于
// android:extractNativeLibs="false"）：libvmpreload.so / libdobby.so 这些原生库
// 只存在于 base.apk 里，磁盘上没有实体文件。此时 dladdr() 给出的路径形如
//   /data/app/~~xxx==/xin.micro.blackboxa64-yyy==/base.apk!/lib/arm64-v8a/libvmpreload.so
// 而 LD_PRELOAD 必须是一个真实路径（bionic 打开预加载库时不认 zip 内路径），
// 所以启动阶段要把 shim 及其依赖从 APK 里解出来，落到应用私有目录。
//
// useLegacyPackaging=false 时 AGP 会把原生库按 STORED（不压缩、页对齐）写进
// APK —— 这是系统能直接 mmap 加载它们的前提。因此解包等价于按 local header
// 偏移原样拷贝字节，不需要在这里实现 inflate；万一遇到压缩条目就放弃注入，
// 保持修改前的行为（访客进程没有路径 hook，但至少不会更糟）。
constexpr char kShimLibraryName[] = "libvmpreload.so";
constexpr char kApkEntryMarker[] = "!/";
constexpr size_t kZipNameCapacity = 512;
constexpr size_t kZipChunkSize = 4096;
// EOCD 固定 22 字节 + 最多 65535 字节注释。
constexpr size_t kZipTailCapacity = 65557;

// shim 的依赖：只列真正需要的几个。缺失的条目会被跳过（例如静态 STL 时没有
// libc++_shared.so），不影响结果。
const char *const kShimLibraries[] = {
        "libvmpreload.so",
        "libdobby.so",
        "libc++_shared.so",
};

const char *const kAbiDirectories[] = {
        "arm64",
        "arm64-v8a",
        "x86_64",
        "x86",
};

bool read_at(int fd, off_t offset, void *buffer, size_t length) {
    char *out = static_cast<char *>(buffer);
    size_t done = 0;
    while (done < length) {
        const ssize_t count =
            pread(fd, out + done, length - done, offset + static_cast<off_t>(done));
        if (count <= 0) {
            return false;
        }
        done += static_cast<size_t>(count);
    }
    return true;
}

uint16_t zip_u16(const unsigned char *data) {
    return static_cast<uint16_t>(data[0] | (data[1] << 8));
}

uint32_t zip_u32(const unsigned char *data) {
    return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
           (static_cast<uint32_t>(data[2]) << 16) |
           (static_cast<uint32_t>(data[3]) << 24);
}

const char *path_basename(const char *path) {
    if (path == nullptr) {
        return nullptr;
    }
    const char *slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

bool join_path(char *out, size_t capacity, const char *directory, const char *name) {
    Writer writer{out, capacity};
    writer.append(directory);
    writer.append_char('/');
    writer.append(name);
    return writer.ok;
}

// 已解包的库是否仍然对应当前 APK：大小一致、而且比 APK 新。
// 只比大小不够——重新编译有可能产出同样大小的 .so，那样会一直加载旧 shim。
bool file_is_current(const char *path, uint32_t size, time_t apk_mtime) {
    struct stat info {};
    if (sys_fstatat(AT_FDCWD, path, &info, 0) != 0) {
        return false;
    }
    if (!S_ISREG(info.st_mode) || info.st_size != static_cast<off_t>(size)) {
        return false;
    }
    return info.st_mtime >= apk_mtime;
}

// 条目名是否是需要的原生库：要求 ".../<libname>"（APK 内是 lib/<abi>/<libname>）。
bool zip_entry_is_shim_library(const char *name, size_t length) {
    for (const char *library : kShimLibraries) {
        const size_t library_length = strlen(library);
        if (length > library_length && name[length - library_length - 1] == '/' &&
            memcmp(name + length - library_length, library, library_length) == 0) {
            return true;
        }
    }
    return false;
}

// 把一条 STORED 条目按 local header 偏移原样拷出来。
bool extract_zip_entry(int apk, uint32_t local_offset, uint16_t method, uint32_t size,
                       const char *destination) {
    if (method != 0) {
        return false;  // 需要 inflate，这里不支持
    }

    unsigned char header[30];
    if (!read_at(apk, static_cast<off_t>(local_offset), header, sizeof(header))) {
        return false;
    }
    if (zip_u32(header) != 0x04034b50u) {
        return false;
    }
    const off_t data_offset = static_cast<off_t>(local_offset) + 30 +
                              zip_u16(header + 26) + zip_u16(header + 28);

    // 先写同目录临时文件，再 rename 覆盖目标。
    // 原因：目标文件建好后是 0500（只读写不给写），升级 APK 后新一轮解包如果用
    // O_TRUNC 直接打开旧文件会 EACCES，结果“shim 物化失败 → 访客进程拿不到
    // LD_PRELOAD → 所有路径 hook 失效”，表现为 bash 报 "id: command not found"。
    // rename 只要求目录可写，而且能保证目标要么是旧的完整文件，要么是新的完整文件。
    char temporary[PATH_MAX];
    {
        Writer writer{temporary, sizeof(temporary)};
        writer.append(destination);
        writer.append(".new.");
        char number[16];
        format_decimal(getpid(), number, sizeof(number));
        writer.append(number);
        if (!writer.ok) {
            return false;
        }
    }
    sys_unlink(temporary);

    const int out = sys_open(temporary, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    if (out < 0) {
        return false;
    }

    static unsigned char buffer[kZipChunkSize];
    uint32_t copied = 0;
    bool ok = true;
    while (copied < size) {
        size_t chunk = size - copied;
        if (chunk > sizeof(buffer)) {
            chunk = sizeof(buffer);
        }
        if (!read_at(apk, data_offset + static_cast<off_t>(copied), buffer, chunk)) {
            ok = false;
            break;
        }
        size_t written = 0;
        while (written < chunk) {
            const ssize_t count = write(out, buffer + written, chunk - written);
            if (count <= 0) {
                ok = false;
                break;
            }
            written += static_cast<size_t>(count);
        }
        if (!ok) {
            break;
        }
        copied += static_cast<uint32_t>(chunk);
    }

    close(out);
    if (!ok) {
        sys_unlink(temporary);
        return false;
    }
    // 与旧文件保持同样的权限（只读 + 可执行），失败也不影响加载，故忽略返回值。
    sys_chmod(temporary, 0500);
    if (sys_renameat(AT_FDCWD, temporary, AT_FDCWD, destination) != 0) {
        sys_unlink(temporary);
        return false;
    }
    return true;
}

// 遍历中央目录，把 shim 及其依赖解到 shim_dir。
// 已经存在且大小一致的库直接跳过（每次启动都重写一遍没有意义）。
bool materialize_shim(const char *apk_path, const char *shim_dir) {
    if (sys_mkdir(shim_dir, 0700) != 0 && errno != EEXIST) {
        return false;
    }

    const int apk = sys_open(apk_path, O_RDONLY | O_CLOEXEC, 0);
    if (apk < 0) {
        return false;
    }

    struct stat info {};
    if (sys_fstatat(AT_FDCWD, apk_path, &info, 0) != 0 || info.st_size <= 22) {
        close(apk);
        return false;
    }

    static unsigned char tail[kZipTailCapacity];
    size_t tail_length = static_cast<size_t>(info.st_size);
    if (tail_length > sizeof(tail)) {
        tail_length = sizeof(tail);
    }
    if (!read_at(apk, info.st_size - static_cast<off_t>(tail_length), tail, tail_length)) {
        close(apk);
        return false;
    }

    // 从尾往前找最后一个 EOCD（注释里可能恰好出现同样的魔数，取最后一个是安全的）。
    size_t eocd = static_cast<size_t>(-1);
    for (size_t i = tail_length; i >= 22; --i) {
        if (zip_u32(tail + i - 22) == 0x06054b50u) {
            eocd = i - 22;
            break;
        }
    }
    if (eocd == static_cast<size_t>(-1)) {
        close(apk);
        return false;
    }

    const unsigned long total = zip_u16(tail + eocd + 10);
    off_t cursor = static_cast<off_t>(zip_u32(tail + eocd + 16));
    bool has_shim = false;

    for (unsigned long index = 0; index < total; ++index) {
        unsigned char header[46];
        if (!read_at(apk, cursor, header, sizeof(header))) {
            break;
        }
        if (zip_u32(header) != 0x02014b50u) {
            break;
        }

        const uint16_t method = zip_u16(header + 10);
        const uint32_t compressed = zip_u32(header + 20);
        const uint32_t uncompressed = zip_u32(header + 24);
        const uint16_t name_length = zip_u16(header + 28);
        const uint16_t extra_length = zip_u16(header + 30);
        const uint16_t comment_length = zip_u16(header + 32);
        const uint32_t local_offset = zip_u32(header + 42);

        if (name_length > 0 && name_length < kZipNameCapacity) {
            char name[kZipNameCapacity];
            if (read_at(apk, cursor + 46, name, name_length)) {
                name[name_length] = '\0';
                if (zip_entry_is_shim_library(name, name_length)) {
                    char destination[PATH_MAX];
                    if (join_path(destination, sizeof(destination), shim_dir,
                                  path_basename(name))) {
                        const bool present =
                            file_is_current(destination, uncompressed, info.st_mtime);
                        const bool ready =
                            present || extract_zip_entry(apk, local_offset, method,
                                                         compressed, destination);
                        if (ready && strcmp(path_basename(name), kShimLibraryName) == 0) {
                            has_shim = true;
                        }
                    }
                }
            }
        }

        cursor += static_cast<off_t>(46) + name_length + extra_length + comment_length;
    }

    close(apk);
    return has_shim;
}

// 把 dir 采纳为 shim 目录（要求 dir/libvmpreload.so 真实存在）。
bool adopt_shim_dir(const char *directory) {
    char path[PATH_MAX];
    if (!join_path(path, sizeof(path), directory, kShimLibraryName)) {
        return false;
    }

    const int fd = sys_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    close(fd);

    const size_t directory_length = strlen(directory);
    const size_t path_length = strlen(path);
    if (directory_length + 1 > sizeof(g_state.shim_dir) ||
        path_length + 1 > sizeof(g_state.shim_path)) {
        return false;
    }
    memcpy(g_state.shim_dir, directory, directory_length + 1);
    memcpy(g_state.shim_path, path, path_length + 1);
    return true;
}

// /proc/self/cmdline 是 "<包名>[:<进程名后缀>]"，截到 ':' 之前就是包名。
bool current_package_name(char *out, size_t capacity) {
    const int fd = sys_open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    char buffer[256];
    const ssize_t count = read(fd, buffer, sizeof(buffer) - 1);
    close(fd);
    if (count <= 0) {
        return false;
    }
    buffer[count] = '\0';

    size_t length = 0;
    while (length < static_cast<size_t>(count) && buffer[length] != ':' &&
           buffer[length] != '\0') {
        ++length;
    }
    if (length == 0 || length + 1 > capacity) {
        return false;
    }
    memcpy(out, buffer, length);
    out[length] = '\0';
    return true;
}

// /data/app/~~hash==/<package>-<suffix>/base.apk → <package>
// 包名里不允许出现 '-'，所以从最后一个 '-' 截断是安全的。
bool package_from_apk_path(const char *apk_path, char *out, size_t capacity) {
    char directory[PATH_MAX];
    const char *slash = strrchr(apk_path, '/');
    if (slash == nullptr) {
        return false;
    }
    const size_t length = static_cast<size_t>(slash - apk_path);
    if (length + 1 > sizeof(directory)) {
        return false;
    }
    memcpy(directory, apk_path, length);
    directory[length] = '\0';

    const char *name = path_basename(directory);
    const char *dash = strrchr(name, '-');
    const size_t name_length =
        dash != nullptr ? static_cast<size_t>(dash - name) : strlen(name);
    if (name_length == 0 || name_length + 1 > capacity) {
        return false;
    }
    memcpy(out, name, name_length);
    out[name_length] = '\0';
    return true;
}

// shim 落地目录：<应用私有目录>/files/.shim。
// 必须是宿主自己的真实目录：注入给访客进程的 LD_PRELOAD 也要指向它，
// 而宿主包自身的路径不会被虚拟根映射（见 redirect.cpp）。
bool resolve_shim_root(char *out, size_t capacity, const char *apk_path) {
    char package[256];
    if (!current_package_name(package, sizeof(package)) &&
        !package_from_apk_path(apk_path, package, sizeof(package))) {
        return false;
    }

    Writer writer{out, capacity};
    writer.append("/data/data/");
    writer.append(package);
    if (!writer.append("/files")) {
        return false;
    }
    if (sys_mkdir(out, 0700) != 0 && errno != EEXIST) {
        return false;
    }
    return writer.append("/.shim");
}

// 定位访客进程要预加载的 libvmpreload.so：
//   1. 实体文件（useLegacyPackaging=true，或访客进程里 LD_PRELOAD 下发的路径）；
//   2. APK 内路径：先试 nativeLibraryDir，再退化成从 APK 解包。
void resolve_guest_shim(const char *self_path) {
    const char *slash = strrchr(self_path, '/');
    if (slash != nullptr) {
        char directory[PATH_MAX];
        const size_t length = static_cast<size_t>(slash - self_path);
        if (length + 1 <= sizeof(directory)) {
            memcpy(directory, self_path, length);
            directory[length] = '\0';
            if (adopt_shim_dir(directory)) {
                return;
            }
        }
    }

    const char *marker = strstr(self_path, kApkEntryMarker);
    if (marker == nullptr) {
        LOGW("guest shim not found near %s; guest processes will not be redirected",
             self_path);
        return;
    }

    const size_t apk_length = static_cast<size_t>(marker - self_path);
    char apk_path[PATH_MAX];
    if (apk_length + 1 > sizeof(apk_path)) {
        return;
    }
    memcpy(apk_path, self_path, apk_length);
    apk_path[apk_length] = '\0';

    // 2a. 有些打包方式仍会把原生库解到 nativeLibraryDir，先按 ABI 目录试一下。
    char apk_directory[PATH_MAX];
    const char *apk_slash = strrchr(apk_path, '/');
    if (apk_slash != nullptr) {
        const size_t length = static_cast<size_t>(apk_slash - apk_path);
        if (length + 1 <= sizeof(apk_directory)) {
            memcpy(apk_directory, apk_path, length);
            apk_directory[length] = '\0';
            for (const char *abi : kAbiDirectories) {
                char candidate[PATH_MAX];
                Writer writer{candidate, sizeof(candidate)};
                writer.append(apk_directory);
                writer.append("/lib/");
                writer.append(abi);
                if (writer.ok && adopt_shim_dir(candidate)) {
                    return;
                }
            }
        }
    }

    // 2b. 从 APK 里把 shim 解到应用私有目录。
    char shim_root[PATH_MAX];
    if (!resolve_shim_root(shim_root, sizeof(shim_root), apk_path)) {
        LOGW("guest shim root unavailable for %s; guest processes will not be redirected",
             apk_path);
        return;
    }
    if (materialize_shim(apk_path, shim_root) && adopt_shim_dir(shim_root)) {
        LOGI("guest shim materialized at %s", g_state.shim_path);
        return;
    }

    // 解包失败（例如 APK 里的原生库被压缩、zip 结构异常）时，宁可退回上一轮成功
    // 物化的旧版本，也不要让访客进程在“完全没有路径 hook”的情况下裸跑：那种情况
    // 下 bash 连 `id` 都找不到（PATH 里的 /data/data/com.termux/... 是虚拟路径），
    // 表现为 exit 127 + "command not found"。
    if (adopt_shim_dir(shim_root)) {
        LOGW("failed to materialize guest shim from %s; reusing existing %s",
             apk_path, g_state.shim_path);
        return;
    }

    LOGW("failed to materialize guest shim from %s; guest processes will not be redirected",
         apk_path);
}

}  // namespace

void prepare_exec_hook() {
    if (g_ready.load(std::memory_order_acquire)) {
        return;
    }

    // 先发布一份完整的重定向快照，保证 hook 上线后读到的是完整配置。
    refresh_redirect_snapshot();

    // shim 定位：dladdr 拿到的是本库自身的加载路径。
    //   - useLegacyPackaging=true：同目录下的实体 libvmpreload.so 直接可用；
    //   - useLegacyPackaging=false（本 APK 的实际情况）：路径指向 APK 内的
    //     ".../base.apk!/lib/arm64-v8a/libvmpreload.so"，这里会把它解到私有目录。
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&hooked_execve), &info) != 0 &&
        info.dli_fname != nullptr) {
        resolve_guest_shim(info.dli_fname);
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

    // 兜底：访客原生程序基本都在 <prefix>/bin 下，库在 <prefix>/lib。
    // 万一某个程序没有 DT_RUNPATH（或 RUNPATH 解析失败），按目录约定补上，
    // 否则 Termux 的 bash 会报 "libandroid-support.so not found"。
    if (guest_elf != nullptr && library_list.length == 0 && library_list.ok) {
        const char *slash = strrchr(guest_elf, '/');
        if (slash != nullptr) {
            char directory[PATH_MAX];
            const size_t length = static_cast<size_t>(slash - guest_elf);
            if (length + 1 <= sizeof(directory)) {
                memcpy(directory, guest_elf, length);
                directory[length] = '\0';
                if (strcmp(path_basename(directory), "bin") == 0) {
                    char lib_directory[PATH_MAX];
                    Writer writer{lib_directory, sizeof(lib_directory)};
                    writer.append(directory);
                    writer.append("/../lib");
                    struct stat info {};
                    if (writer.ok &&
                        sys_fstatat(AT_FDCWD, lib_directory, &info, 0) == 0 &&
                        S_ISDIR(info.st_mode)) {
                        library_list.add(lib_directory);
                        env_changed = true;
                    }
                }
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

    // RUNPATH 映射出来的目录必须无条件下发：Termux 的原生程序在 Android 7+
    // 上靠 DT_RUNPATH 找库，并且 Termux 自己会主动从环境里删掉 LD_LIBRARY_PATH
    // （见 TermuxShellEnvironment：x86 之外的分支执行 environment.remove）。
    // 所以这里不能等调用方先给 LD_LIBRARY_PATH，否则 bash 会报
    // "library libandroid-support.so not found: needed by main executable"。
    if (library_list.length != 0) {
        has_ld_library_path = true;
        env_changed = true;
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
