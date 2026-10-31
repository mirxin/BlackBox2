#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "maps_util.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "../log.h"

namespace box::syscall_hook
{

    namespace
    {

        // 本框架注入的 native 库：它们是我们自己的执行体，不属于应用 so。
        bool is_injected_library_name(const char *name)
        {
            static const char *const kInjectedNames[] = {
                "libvmcore.so",
                "libvmpreload.so",
                "libdobby.so",
                "liblsplant.so",
                "liblzma.so",
            };

            if (name == nullptr)
            {
                return false;
            }

            for (const char *injected : kInjectedNames)
            {
                if (strcmp(name, injected) == 0)
                {
                    return true;
                }
            }
            return false;
        }

        // 一行最长是 "地址-地址 权限 offset dev inode 路径"；路径按 PATH_MAX 截断。
        constexpr size_t kMapsLineSize = PATH_MAX + 128;

        // 解析一行地图；字段不足或区间非法时返回 false（该行被忽略）。
        bool parse_maps_line(const char *line, MapsEntry *entry)
        {
            if (line == nullptr || entry == nullptr)
            {
                return false;
            }

            unsigned long start = 0;
            unsigned long end = 0;
            unsigned long offset = 0;
            unsigned long inode = 0;
            char perm[8] = {};
            char dev[16] = {};
            int path_offset = 0;

            const int fields = sscanf(line, "%lx-%lx %7s %lx %15s %lu %n",
                                      &start, &end, perm, &offset, dev, &inode,
                                      &path_offset);

            if (fields < 6 || end <= start)
            {
                return false;
            }

            entry->start = static_cast<uintptr_t>(start);
            entry->end = static_cast<uintptr_t>(end);
            entry->offset = static_cast<uint64_t>(offset);
            memcpy(entry->perm, perm, sizeof(entry->perm));

            const char *path = (path_offset > 0 && static_cast<size_t>(path_offset) < strlen(line))
                                   ? line + path_offset
                                   : "";

            while (*path == ' ' || *path == '\t')
            {
                ++path;
            }

            size_t path_length = strcspn(path, "\r\n");
            if (path_length >= sizeof(entry->path))
            {
                path_length = sizeof(entry->path) - 1;
            }
            memcpy(entry->path, path, path_length);
            entry->path[path_length] = '\0';
            return true;
        }

    } // namespace

    // 直接用 syscall 读 /proc/self/maps，不经 stdio，也不经 libc 的 open/read/close。
    //
    // 三条理由：
    //   1. hide 模块 hook 了 libc 的 read/close 来做 maps 过滤，每次 fopen/fgets 都会
    //      在 g_streams[fd] 里建档；fclose 走的是 bionic 内部的 hidden __close，
    //      绕开 close hook 后这条记录不会被回收，fd 复用时会误把普通文件当成 maps
    //      解析（上一轮 vfork 子进程堆损坏那条链的一环）。
    //   2. 本函数会在 Dobby 的 instrument 回调里被调用（query_memory_range 校验
    //      caller / mprotect 目标），在回调里调用被 hook 的 read 会递归进 hide/io 的
    //      hook，最坏情况是死锁。
    //   3. 后台线程要反复轮询，省掉 FILE 的堆分配。
    //
    // 代价：读到的是内核层面的真实 maps。hide 的过滤只作用于应用自己发起的 read，
    // 而本模块要判断的就是“真实映射是否可读可执行”，这正是我们需要的。
    bool for_each_maps_entry(const std::function<bool(const MapsEntry &)> &fn)
    {
        if (!fn)
        {
            return false;
        }

        const int fd = static_cast<int>(
            syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
        if (fd < 0)
        {
            LOGE("syscall scan: unable to open /proc/self/maps: errno=%d", errno);
            return false;
        }

        char line[kMapsLineSize];
        size_t line_length = 0;
        // 本行超过 line 容量时丢弃多余部分（maps 的路径最多 PATH_MAX，正常不会溢出）。
        bool line_truncated = false;
        bool keep_going = true;
        bool read_failed = false;

        // 追加一段字节；超出容量后只标记截断，等这一行结束再整体丢弃。
        const auto append = [&](const char *data, size_t size)
        {
            if (line_truncated || size == 0)
            {
                return;
            }
            const size_t room = sizeof(line) - 1 - line_length;
            if (size > room)
            {
                memcpy(line + line_length, data, room);
                line_length += room;
                line_truncated = true;
                return;
            }
            memcpy(line + line_length, data, size);
            line_length += size;
        };

        // 处理一行；返回 false 表示调用方要求提前结束。
        const auto flush_line = [&]() -> bool
        {
            bool want_more = true;
            if (!line_truncated && line_length > 0)
            {
                line[line_length] = '\0';
                MapsEntry entry;
                if (parse_maps_line(line, &entry))
                {
                    want_more = fn(entry);
                }
            }
            line_length = 0;
            line_truncated = false;
            return want_more;
        };

        char chunk[4096];

        while (keep_going)
        {
            const long got = syscall(SYS_read, fd, chunk, sizeof(chunk));
            if (got < 0)
            {
                if (errno == EINTR)
                {
                    continue;
                }
                read_failed = true;
                break;
            }
            if (got == 0)
            {
                break;
            }

            const char *cursor = chunk;
            const char *const end = chunk + got;
            while (keep_going)
            {
                const char *newline =
                    static_cast<const char *>(memchr(cursor, '\n', static_cast<size_t>(end - cursor)));
                if (newline == nullptr)
                {
                    append(cursor, static_cast<size_t>(end - cursor));
                    break;
                }
                append(cursor, static_cast<size_t>(newline - cursor));
                keep_going = flush_line();
                cursor = newline + 1;
            }
        }

        // /proc/self/maps 正常以换行结束，但不依赖这一点：尾部的半行也要处理。
        if (keep_going && line_length > 0)
        {
            flush_line();
        }

        syscall(SYS_close, fd);

        if (read_failed)
        {
            LOGE("syscall scan: unable to read /proc/self/maps: errno=%d", errno);
            return false;
        }
        return true;
    }

    const char *basename_of(const char *path)
    {
        if (path == nullptr)
        {
            return nullptr;
        }
        const char *name = strrchr(path, '/');
        return name == nullptr ? path : name + 1;
    }

    bool path_ends_with(const char *value, const char *suffix)
    {
        if (value == nullptr || suffix == nullptr)
        {
            return false;
        }
        const size_t value_length = strlen(value);
        const size_t suffix_length = strlen(suffix);
        if (value_length < suffix_length)
        {
            return false;
        }
        return strcmp(value + value_length - suffix_length, suffix) == 0;
    }

    std::string strip_deleted_suffix(const char *path)
    {
        if (path == nullptr)
        {
            return {};
        }

        static const char kDeletedSuffix[] = " (deleted)";
        const size_t deleted_length = sizeof(kDeletedSuffix) - 1;

        std::string value(path);

        if (value.size() > deleted_length &&
            value.compare(value.size() - deleted_length, deleted_length, kDeletedSuffix) == 0)
        {
            value.resize(value.size() - deleted_length);
        }

        return value;
    }

    bool path_has_shared_object_suffix(const char *path)
    {
        if (path == nullptr)
        {
            return false;
        }

        const char *dot = strstr(path, ".so");
        if (dot == nullptr)
        {
            return false;
        }

        const char *cursor = dot + 3;
        if (*cursor == '\0')
        {
            return true; // foo.so
        }
        if (*cursor != '.')
        {
            return false; // foo.something：".so" 只是文件名的一部分
        }

        // foo.so.1 / foo.so.1.2：只接受数字与点，避免把 ".so" 之后的普通单词当成版本号。
        for (++cursor; *cursor != '\0'; ++cursor)
        {
            if ((*cursor < '0' || *cursor > '9') && *cursor != '.')
            {
                return false;
            }
        }
        return true;
    }

    bool is_system_library_path(const char *path)
    {
        if (path == nullptr || path[0] != '/')
        {
            return false;
        }

        static const char *const kSystemPrefixes[] = {
            "/apex/",
            "/system/",
            "/system_ext/",
            "/vendor/",
            "/product/",
            "/odm/",
            "/oem/",
            "/bionic/",
            "/data/asan/",
            "/data/nativetest/",
            "/data/nativetest64/",
            "/data/local/tmp/",
            "/sbin/",
            "/bin/",
            "/lib/",
            "/lib64/",
            "/usr/lib/",
            "/usr/lib64/",
        };

        for (const char *prefix : kSystemPrefixes)
        {
            if (strncmp(path, prefix, strlen(prefix)) == 0)
            {
                return true;
            }
        }

        return false;
    }

    namespace
    {

        // 本框架自己加载的库所在的目录：插件缓存（kirito / boxdebug ...）、
        // preload 用的 shim、虚拟系统镜像。
        //
        // 这些 so 由框架自己 dlopen，路径落在宿主的数据目录里，但和访客应用的 so
        // 毫无关系：扫描它们既没有意义（里面没有需要拦截的访客 syscall），又会干扰
        // 插件自己的加载时序。这里按目录排除而不是按文件名排除，是因为插件由用户
        // 自己编译，文件名完全可能和访客 so 重名（例如 libexample.so）。
        bool is_framework_owned_directory(const std::string &path)
        {
            static const char *const kOwnedDirectories[] = {
                "/virtual/cache/",  // 插件缓存：kirito / boxdebug / 解包出来的 so
                "/virtual/system/", // 虚拟系统镜像（system apk / jar）
                "/files/.shim/",    // guest shim（libvmpreload.so 的副本）
            };

            for (const char *directory : kOwnedDirectories)
            {
                if (path.find(directory) != std::string::npos)
                {
                    return true;
                }
            }
            return false;
        }

    } // namespace

    bool is_app_so_path(const char *path)
    {
        if (path == nullptr || path[0] != '/')
        {
            return false; // 只有解析成绝对路径之后才能判断
        }

        const std::string normalized = strip_deleted_suffix(path);

        if (normalized.empty())
        {
            return false;
        }
        if (!path_has_shared_object_suffix(normalized.c_str()))
        {
            return false;
        }
        if (is_system_library_path(normalized.c_str()))
        {
            return false;
        }
        if (is_framework_owned_directory(normalized))
        {
            return false;
        }
        if (is_injected_library_name(basename_of(normalized.c_str())))
        {
            return false;
        }
        return true;
    }

    bool is_worth_scanning(const char *requested_path)
    {
        if (requested_path == nullptr || requested_path[0] == '\0')
        {
            return false;
        }

        const char *name = basename_of(requested_path);
        if (name == nullptr || name[0] == '\0' || !path_has_shared_object_suffix(name))
        {
            return false; // .apk / 资源文件 / 非共享库
        }

        if (is_injected_library_name(name))
        {
            return false;
        }

        if (requested_path[0] == '/' && is_system_library_path(requested_path))
        {
            return false;
        }

        if (requested_path[0] == '/' &&
            is_framework_owned_directory(strip_deleted_suffix(requested_path)))
        {
            return false;
        }

        return true;
    }

    bool query_memory_range(uintptr_t address, size_t length, MemoryRangeState *state)
    {
        if (state == nullptr || length == 0 || address == 0)
        {
            return false;
        }

        const uintptr_t end = address + length;
        if (end <= address)
        {
            return false; // 溢出
        }

        uintptr_t cursor = address;
        bool covered = true;
        bool all_executable = true;
        bool all_readable = true;

        const bool maps_ok = for_each_maps_entry([&](const MapsEntry &entry)
                                                 {
        if (entry.end <= cursor) {
            return true;
        }
        if (entry.start > cursor) {
            // 中间有空洞：区间没有被完整映射，mprotect 也不会成功。
            covered = false;
            return false;
        }

        if (strchr(entry.perm, 'x') == nullptr) {
            all_executable = false;
        }
        if (strchr(entry.perm, 'r') == nullptr) {
            all_readable = false;
        }

        cursor = std::min(entry.end, end);
        return cursor < end; });

        if (!maps_ok)
        {
            return false;
        }

        *state = MemoryRangeState{};
        state->fully_mapped = covered && cursor >= end;
        state->all_executable = state->fully_mapped && all_executable;
        state->all_readable = state->fully_mapped && all_readable;

        return true;
    }

    bool find_mapped_module_base(const char *module_name, uintptr_t *base,
                                 std::string *real_path)
    {
        if (module_name == nullptr || module_name[0] == '\0' || base == nullptr)
        {
            return false;
        }

        uintptr_t found_base = 0;
        std::string found_path;

        for_each_maps_entry([&](const MapsEntry &entry)
                            {
        if (entry.path[0] == '\0' || entry.offset != 0) {
            return true;  // 只看 ELF 头所在的映射
        }

        if (entry.path[0] != '/') {
            return true;  // 匿名映射 / memfd 之类，不按名字匹配
        }

        const std::string mapped = strip_deleted_suffix(entry.path);
        const char *name = basename_of(mapped.c_str());

        if (name == nullptr || strcmp(name, module_name) != 0) {
            return true;
        }

        found_base = entry.start;
        found_path = std::move(mapped);
        return false; });

        if (found_base == 0)
        {
            return false;
        }

        *base = found_base;

        if (real_path != nullptr)
        {
            *real_path = std::move(found_path);
        }

        return true;
    }

} // namespace box::syscall
