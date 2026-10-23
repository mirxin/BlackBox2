#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "maps_util.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>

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

    } // namespace

    bool for_each_maps_entry(const std::function<bool(const MapsEntry &)> &fn)
    {
        if (!fn)
        {
            return false;
        }

        FILE *maps = fopen("/proc/self/maps", "r");
        if (maps == nullptr)
        {
            LOGE("syscall scan: unable to open /proc/self/maps");
            return false;
        }

        // 一行最长是 "地址-地址 权限 offset dev inode 路径"；路径按 PATH_MAX 截断。
        char line[PATH_MAX + 128];

        while (fgets(line, sizeof(line), maps) != nullptr)
        {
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
                continue;
            }

            MapsEntry entry;
            entry.start = static_cast<uintptr_t>(start);
            entry.end = static_cast<uintptr_t>(end);
            entry.offset = static_cast<uint64_t>(offset);
            memcpy(entry.perm, perm, sizeof(entry.perm));

            const char *path = (path_offset > 0 && static_cast<size_t>(path_offset) < sizeof(line))
                                   ? line + path_offset
                                   : "";

            while (*path == ' ' || *path == '\t')
            {
                ++path;
            }

            size_t path_length = strcspn(path, "\r\n");
            if (path_length >= sizeof(entry.path))
            {
                path_length = sizeof(entry.path) - 1;
            }
            memcpy(entry.path, path, path_length);
            entry.path[path_length] = '\0';

            if (!fn(entry))
            {
                break;
            }
        }

        fclose(maps);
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
