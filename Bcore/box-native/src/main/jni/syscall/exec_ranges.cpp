#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "exec_ranges.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <elf.h>
#include <link.h>
#include <limits.h>
#include <unistd.h>

#include "../log.h"
#include "maps_util.h"

namespace box::syscall_hook
{

    bool ranges_overlap(uintptr_t a_start, uintptr_t a_end,
                        uintptr_t b_start, uintptr_t b_end)
    {
        return a_start < b_end && b_start < a_end;
    }

    bool collect_exec_maps_ranges(const std::string &file_path,
                                  std::vector<ExecRange> *out)
    {
        if (out == nullptr)
        {
            return false;
        }

        const std::string wanted = strip_deleted_suffix(file_path.c_str());
        if (wanted.empty())
        {
            return true;
        }

        return for_each_maps_entry([&](const MapsEntry &entry)
                                   {
        if (entry.path[0] == '\0') {
            return true;
        }
        if (strchr(entry.perm, 'x') == nullptr || strchr(entry.perm, 'r') == nullptr) {
            // 非可读可执行映射：扫描器要直接读内存，这种区间不能用。
            return true;
        }

        const std::string mapped = strip_deleted_suffix(entry.path);
        if (mapped != wanted) {
            return true;
        }

        out->push_back(ExecRange{entry.start, entry.end});
        return true; });
    }

    namespace
    {

        bool read_self_exe(char *out, size_t size)
        {
            if (out == nullptr || size == 0)
            {
                return false;
            }
            const ssize_t length = readlink("/proc/self/exe", out, size - 1);
            if (length <= 0)
            {
                out[0] = '\0';
                return false;
            }
            out[length] = '\0';
            return true;
        }

        // 找到包含 address 的映射（要求 file offset == 0，即 ELF 头所在的那一页），
        // 返回它去掉 "(deleted)" 之后的路径。
        bool resolve_containing_path(uintptr_t address, char *out, size_t size)
        {
            if (out == nullptr || size == 0)
            {
                return false;
            }

            std::string found;
            bool found_any = false;

            for_each_maps_entry([&](const MapsEntry &entry)
                                {
        if (address < entry.start || address >= entry.end) {
            return true;
        }
        // address 只可能落在一条映射里；命中但不是 ELF 头映射就说明这是模块中段。
        if (entry.offset != 0 || entry.path[0] == '\0') {
            return false;
        }
        found = strip_deleted_suffix(entry.path);
        found_any = true;
        return false; });

            if (!found_any || found.empty())
            {
                return false;
            }

            snprintf(out, size, "%s", found.c_str());
            return true;
        }

        struct MainLookup
        {
            uintptr_t bias = 0;
            const void *phdr = nullptr;
            size_t phnum = 0;
            bool found = false;
        };

        int main_phdr_callback(struct dl_phdr_info *info, size_t, void *data)
        {
            auto *lookup = static_cast<MainLookup *>(data);
            if (info == nullptr || lookup == nullptr)
            {
                return 1;
            }

            // 主程序在 dl_iterate_phdr 里是第一个条目，且 dlpi_name 为空。
            if (info->dlpi_name != nullptr && info->dlpi_name[0] != '\0')
            {
                return 0;
            }

            lookup->bias = static_cast<uintptr_t>(info->dlpi_addr);
            lookup->phdr = info->dlpi_phdr;
            lookup->phnum = info->dlpi_phnum;
            lookup->found = true;
            return 1;
        }

        struct LibraryLookup
        {
            const std::string *wanted = nullptr;
            const char *wanted_name = nullptr;
            uintptr_t bias = 0;
            const void *phdr = nullptr;
            size_t phnum = 0;
            bool exact = false;

            bool basename_found = false;
            bool basename_ambiguous = false;
            uintptr_t basename_bias = 0;
            const void *basename_phdr = nullptr;
            size_t basename_phnum = 0;
        };

        int library_phdr_callback(struct dl_phdr_info *info, size_t, void *data)
        {
            auto *lookup = static_cast<LibraryLookup *>(data);
            if (info == nullptr || lookup == nullptr)
            {
                return 1;
            }
            if (info->dlpi_name == nullptr || info->dlpi_name[0] == '\0')
            {
                return 0; // main executable 不参与 SO 匹配
            }

            const std::string name = strip_deleted_suffix(info->dlpi_name);
            if (name == *lookup->wanted)
            {
                lookup->bias = static_cast<uintptr_t>(info->dlpi_addr);
                lookup->phdr = info->dlpi_phdr;
                lookup->phnum = info->dlpi_phnum;
                lookup->exact = true;
                return 1;
            }

            // 完整路径不同（相对路径 / 软链接）时按 basename 兜底，但要求唯一。
            const char *name_base = basename_of(name.c_str());
            if (name_base != nullptr && strcmp(name_base, lookup->wanted_name) == 0)
            {
                if (lookup->basename_found)
                {
                    lookup->basename_ambiguous = true;
                }
                else
                {
                    lookup->basename_bias = static_cast<uintptr_t>(info->dlpi_addr);
                    lookup->basename_phdr = info->dlpi_phdr;
                    lookup->basename_phnum = info->dlpi_phnum;
                    lookup->basename_found = true;
                }
            }

            return 0;
        }

    } // namespace

    void collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                 const void *phdr, size_t phnum,
                                 std::vector<ExecRange> *out)
    {
        if (out == nullptr || phdr == nullptr || phnum == 0)
        {
            return;
        }

        if (path == nullptr || path[0] != '/')
        {
            LOGD("syscall scan: %s has no absolute path; skip range resolution",
                 path != nullptr && path[0] != '\0' ? path : "(unknown)");
            return;
        }

        std::vector<ExecRange> maps_ranges;
        if (!collect_exec_maps_ranges(std::string(path), &maps_ranges))
        {
            // maps 打不开时无法证明内存可读，宁可不扫，也不冒 SIGSEGV 的风险。
            LOGW("syscall scan: /proc/self/maps unavailable; skip scanning %s", path);
            return;
        }

        if (maps_ranges.empty())
        {
            LOGD("syscall scan: %s has no readable executable mapping, skip", path);
            return;
        }

        const auto *headers = static_cast<const ElfW(Phdr) *>(phdr);

        for (size_t i = 0; i < phnum; ++i)
        {
            const ElfW(Phdr) &p = headers[i];
            if (p.p_type != PT_LOAD || (p.p_flags & PF_X) == 0 || p.p_memsz == 0)
            {
                continue;
            }

            const uintptr_t elf_start = load_bias + p.p_vaddr;
            const uintptr_t elf_end = elf_start + p.p_memsz;

            for (const ExecRange &mapping : maps_ranges)
            {
                if (!ranges_overlap(elf_start, elf_end, mapping.start, mapping.end))
                {
                    continue;
                }
                const uintptr_t start = std::max(elf_start, mapping.start);
                const uintptr_t end = std::min(elf_end, mapping.end);
                if (start < end)
                {
                    out->push_back(ExecRange{start, end});
                }
            }
        }
    }

    bool collect_loaded_library_ranges(const std::string &path,
                                       std::vector<ExecRange> *out)
    {
        if (out == nullptr)
        {
            return false;
        }

        out->clear();

        const std::string wanted = strip_deleted_suffix(path.c_str());
        if (wanted.empty())
        {
            return false;
        }

        LibraryLookup lookup;
        lookup.wanted = &wanted;
        lookup.wanted_name = basename_of(wanted.c_str());
        if (lookup.wanted_name == nullptr)
        {
            return false;
        }

        dl_iterate_phdr(library_phdr_callback, &lookup);

        const void *phdr = nullptr;
        uintptr_t bias = 0;
        size_t phnum = 0;

        if (lookup.exact)
        {
            phdr = lookup.phdr;
            bias = lookup.bias;
            phnum = lookup.phnum;
        }
        else if (lookup.basename_found)
        {
            if (lookup.basename_ambiguous)
            {
                LOGW("syscall scan: multiple loaded libraries named %s; using the first one",
                     lookup.wanted_name);
            }
            phdr = lookup.basename_phdr;
            bias = lookup.basename_bias;
            phnum = lookup.basename_phnum;
        }

        if (phdr != nullptr)
        {
            collect_exec_elf_ranges(wanted.c_str(), bias, phdr, phnum, out);
        }
        else
        {
            LOGD("syscall scan: %s is not in dl_iterate_phdr yet", wanted.c_str());
        }

        if (out->empty())
        {
            // 兜底：linker 报告的路径可能和我们解析出来的完全不同（namespace /
            // symlink）。maps 的 r+x 映射本身就是安全可读的可执行内存，直接扫它。
            if (!collect_exec_maps_ranges(wanted, out))
            {
                return false;
            }
        }

        return !out->empty();
    }

    bool is_library_linked(const std::string &path)
    {
        const std::string wanted = strip_deleted_suffix(path.c_str());
        if (wanted.empty())
        {
            return false;
        }

        LibraryLookup lookup;
        lookup.wanted = &wanted;
        lookup.wanted_name = basename_of(wanted.c_str());
        if (lookup.wanted_name == nullptr)
        {
            return false;
        }

        // 只做一次 phdr 遍历，不碰 maps、不解析 ELF 段，轮询时没有副作用。
        dl_iterate_phdr(library_phdr_callback, &lookup);
        return lookup.exact || lookup.basename_found;
    }

    bool collect_main_executable_ranges(std::string *path,
                                        std::vector<ExecRange> *out)
    {
        if (out == nullptr)
        {
            return false;
        }

        MainLookup lookup;
        dl_iterate_phdr(main_phdr_callback, &lookup);
        if (!lookup.found)
        {
            LOGW("syscall scan: main executable is not in dl_iterate_phdr");
            return false;
        }

        // bias != 0：主程序是 PIE，load bias 落在 offset 0 的映射里，可直接反查路径。
        // bias == 0：非 PIE，地址 0 没法反查，退回 /proc/self/exe。
        char executable[PATH_MAX] = {};
        if (lookup.bias != 0)
        {
            resolve_containing_path(lookup.bias, executable, sizeof(executable));
        }
        if (executable[0] == '\0')
        {
            read_self_exe(executable, sizeof(executable));
        }

        // 系统进程（例如 app_process / linker64）的 main executable 是 /system/bin/...
        // 不是“直接启动的应用 ELF”，不扫描。
        //
        // 注意：用 linker64 加载 PROGRAM 的启动方式下，dl_iterate_phdr 的第一项仍然是
        // linker64 自己，它的 phdr/bias 不能拿来扫描 PROGRAM；这种情况只能跳过。
        if (executable[0] == '\0' || is_system_library_path(executable))
        {
            LOGI("syscall scan: skip system main executable %s",
                 executable[0] != '\0' ? executable : "(unknown)");
            return false;
        }

        collect_exec_elf_ranges(executable, lookup.bias, lookup.phdr, lookup.phnum, out);

        if (path != nullptr)
        {
            *path = executable;
        }

        return true;
    }

} // namespace box::syscall
