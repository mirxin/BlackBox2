#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall_scan.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string.h>
#include <strings.h>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include "../log.h"
#include "../hook/self_libraries.h"
#include "BinarySyscallFinder.h"
#include "syscall_hook.h" // set_all_executive_mem_syscall_hook() 要补登记 __NR_mprotect

namespace box::syscall_hook
{

    namespace
    {

        // ---------------------------------------------------------------------------
        // maps 解析
        // ---------------------------------------------------------------------------

        // 一行最长是 "地址-地址 权限 offset dev inode 路径"；路径按 PATH_MAX 截断。
        constexpr size_t kMapsLineSize = PATH_MAX + 128;
        constexpr char kDeletedSuffix[] = " (deleted)";
        constexpr size_t kDeletedSuffixLength = sizeof(kDeletedSuffix) - 1;

        bool perm_has(const char *perm, char flag) { return strchr(perm, flag) != nullptr; }
        bool perm_readable(const char *perm) { return perm_has(perm, 'r'); }
        bool perm_executable(const char *perm) { return perm_has(perm, 'x'); }

        bool parse_maps_line(const char *line, MapsEntry *entry)
        {
            if (line == nullptr || entry == nullptr)
                return false;

            unsigned long start = 0;
            unsigned long end = 0;
            unsigned long offset = 0;
            unsigned long inode = 0;
            char perm[8] = {};
            char dev[16] = {};
            int path_offset = 0;

            const int fields = sscanf(line, "%lx-%lx %7s %lx %15s %lu %n",
                                      &start, &end, perm, &offset, dev, &inode, &path_offset);
            if (fields < 6 || end <= start)
                return false;

            entry->start = static_cast<uintptr_t>(start);
            entry->end = static_cast<uintptr_t>(end);
            entry->offset = static_cast<uint64_t>(offset);
            memcpy(entry->perm, perm, sizeof(entry->perm));

            const char *path = (path_offset > 0 && static_cast<size_t>(path_offset) < strlen(line))
                                   ? line + path_offset
                                   : "";
            while (*path == ' ' || *path == '\t')
                ++path;

            size_t length = strcspn(path, "\r\n");
            if (length >= sizeof(entry->path))
                length = sizeof(entry->path) - 1;
            memcpy(entry->path, path, length);
            entry->path[length] = '\0';
            return true;
        }

        // 去掉 " (deleted)" 后缀并写入调用方缓冲（热路径不分配堆内存）。
        const char *strip_deleted_into(const char *path, char *out, size_t size)
        {
            if (out == nullptr || size == 0)
                return "";
            const size_t length = strnlen(path != nullptr ? path : "", size - 1);
            memcpy(out, path != nullptr ? path : "", length);
            out[length] = '\0';
            if (length > kDeletedSuffixLength &&
                strcmp(out + length - kDeletedSuffixLength, kDeletedSuffix) == 0)
            {
                out[length - kDeletedSuffixLength] = '\0';
            }
            return out;
        }

        // ---------------------------------------------------------------------------
        // 路径判定
        // ---------------------------------------------------------------------------

        // 本框架注入的 native 库：我们自己的执行体，不是应用 so。
        //
        // 名单放在 hook/self_libraries.h，与 PLT 后端的「不给自己打补丁」、
        // hide 的 dl_iterate_phdr 过滤共用同一份，避免多处列表走样。
        bool is_injected_library_name(const char *name)
        {
            return box::hook::is_self_library(name);
        }

        // 本框架自己加载的库所在目录：插件缓存、虚拟系统镜像、访客 shim。
        // 按目录排除而不是按文件名：插件由用户编译，文件名可能与访客 so 重名。
        bool is_framework_owned_directory(const char *path)
        {
            static const char *const kOwnedDirectories[] = {
                "/virtual/cache/",  // 插件缓存（kirito / boxdebug / 解包的 so）
                "/virtual/system/", // 虚拟系统镜像
                "/files/.shim/",    // 访客 shim（libvmpreload.so 副本）
            };
            if (path == nullptr)
                return false;
            for (const char *directory : kOwnedDirectories)
            {
                if (strstr(path, directory) != nullptr)
                    return true;
            }
            return false;
        }

        bool ranges_overlap(uintptr_t a_start, uintptr_t a_end,
                            uintptr_t b_start, uintptr_t b_end)
        {
            return a_start < b_end && b_start < a_end;
        }

        // 收集一组“当前可执行”的区间。
        int scan_ranges(const char *source, const std::vector<ExecRange> &ranges,
                        SyscallSiteVisitor visitor)
        {
            int total = 0;
            bool aborted = false;
            for (const ExecRange &range : ranges)
            {
                total += scan_memory_range(source, range.start, range.end, visitor, &aborted);
                if (aborted)
                    break;
            }
            return total;
        }

        // ---------------------------------------------------------------------------
        // dl_iterate_phdr 定位已加载模块
        // ---------------------------------------------------------------------------

        struct LibraryMatch
        {
            uintptr_t bias = 0;
            const void *phdr = nullptr;
            size_t phnum = 0;
            bool found = false;
        };

        struct LibraryQuery
        {
            const char *wanted = nullptr;      // 完整路径（已去 "(deleted)"）
            const char *wanted_name = nullptr; // basename
            LibraryMatch exact;
            LibraryMatch by_name;
            bool name_seen = false;
            bool name_ambiguous = false;
        };

        int library_callback(struct dl_phdr_info *info, size_t, void *data)
        {
            auto *query = static_cast<LibraryQuery *>(data);
            if (info == nullptr || info->dlpi_name == nullptr || info->dlpi_name[0] == '\0')
                return 0; // main executable 不参与 SO 匹配

            char name[PATH_MAX];
            strip_deleted_into(info->dlpi_name, name, sizeof(name));

            if (strcmp(name, query->wanted) == 0)
            {
                query->exact.bias = static_cast<uintptr_t>(info->dlpi_addr);
                query->exact.phdr = info->dlpi_phdr;
                query->exact.phnum = static_cast<size_t>(info->dlpi_phnum);
                query->exact.found = true;
                return 1; // 完整路径命中，停止遍历
            }

            // 完整路径不同（相对路径 / 软链接）时按 basename 兜底，但要求唯一。
            if (strcmp(basename_of(name), query->wanted_name) == 0)
            {
                if (query->name_seen)
                {
                    query->name_ambiguous = true;
                }
                else
                {
                    query->by_name.bias = static_cast<uintptr_t>(info->dlpi_addr);
                    query->by_name.phdr = info->dlpi_phdr;
                    query->by_name.phnum = static_cast<size_t>(info->dlpi_phnum);
                    query->by_name.found = true;
                    query->name_seen = true;
                }
            }
            return 0;
        }

        bool find_library_match(const std::string &path, LibraryMatch *out,
                                bool report_ambiguity)
        {
            char wanted[PATH_MAX];
            strip_deleted_into(path.c_str(), wanted, sizeof(wanted));
            if (wanted[0] == '\0')
                return false;

            LibraryQuery query;
            query.wanted = wanted;
            query.wanted_name = basename_of(wanted);
            dl_iterate_phdr(library_callback, &query);

            if (query.exact.found)
            {
                if (out != nullptr)
                    *out = query.exact;
                return true;
            }
            if (!query.by_name.found)
                return false;
            if (query.name_ambiguous && report_ambiguity)
            {
                LOGW("syscall scan: multiple loaded libraries named %s; using the first one",
                     wanted);
            }
            if (out != nullptr)
                *out = query.by_name;
            return true;
        }

        // ---------------------------------------------------------------------------
        // main executable 定位
        // ---------------------------------------------------------------------------

        bool read_self_exe(char *out, size_t size)
        {
            if (out == nullptr || size == 0)
                return false;
            const ssize_t length = readlink("/proc/self/exe", out, size - 1);
            if (length <= 0)
            {
                out[0] = '\0';
                return false;
            }
            out[length] = '\0';
            return true;
        }

        // 找包含 address 的映射（要求 file offset == 0，即 ELF 头那一页），
        // 返回去掉 "(deleted)" 的路径。
        bool resolve_containing_path(uintptr_t address, char *out, size_t size)
        {
            if (out == nullptr || size == 0)
                return false;

            char found[PATH_MAX] = {};
            for_each_maps_entry([&](const MapsEntry &entry)
                                {
                if (address < entry.start || address >= entry.end) return true;
                // address 只可能落在一条映射里；命中但不是 ELF 头映射说明是模块中段。
                if (entry.offset != 0 || entry.path[0] == '\0') return false;
                strip_deleted_into(entry.path, found, sizeof(found));
                return false; });

            if (found[0] == '\0')
                return false;
            snprintf(out, size, "%s", found);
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
                return 1;
            // 主程序在 dl_iterate_phdr 里是第一个条目，且 dlpi_name 为空。
            if (info->dlpi_name != nullptr && info->dlpi_name[0] != '\0')
                return 0;

            lookup->bias = static_cast<uintptr_t>(info->dlpi_addr);
            lookup->phdr = info->dlpi_phdr;
            lookup->phnum = static_cast<size_t>(info->dlpi_phnum);
            lookup->found = true;
            return 1;
        }

    } // namespace

    // ---------------------------------------------------------------------------
    // Dobby 补丁锁 / maps 遍历
    // ---------------------------------------------------------------------------

    std::mutex &patch_mutex()
    {
        // 函数内 static：整个进程一个实例，且不引入新的 .cpp。
        static std::mutex mutex;
        return mutex;
    }

    bool for_each_maps_entry(const std::function<bool(const MapsEntry &)> &fn)
    {
        if (!fn)
            return false;

        const int fd = static_cast<int>(
            syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
        if (fd < 0)
        {
            LOGE("syscall scan: unable to open /proc/self/maps: errno=%d", errno);
            return false;
        }

        // 线程局部：本函数会被 dlopen 入口回调 / 后台扫描线程调用，调用方栈可能很小
        // （AGENTS_MEMORY §5.4），4KB 定长数组就是要省掉的部分。
        //
        // 回调 fn 里可能再进本函数（crc 的巡检会在扫描回调里再查一次 maps），
        // 但那样也安全：line_length 是栈上的局部量，内层返回后外层从 0 重新 append，
        // 内层写进去的内容会被完整覆盖。
        thread_local char line[kMapsLineSize];
        size_t line_length = 0;
        bool line_truncated = false; // 超长行整体丢弃，等换行再复位
        bool keep_going = true;
        bool read_failed = false;

        const auto append = [&](const char *data, size_t size)
        {
            if (line_truncated || size == 0)
                return;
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

        const auto flush_line = [&]() -> bool
        {
            bool want_more = true;
            if (!line_truncated && line_length > 0)
            {
                line[line_length] = '\0';
                MapsEntry entry;
                if (parse_maps_line(line, &entry))
                    want_more = fn(entry);
            }
            line_length = 0;
            line_truncated = false;
            return want_more;
        };

        // chunk 必须留在栈上：回调 fn() 里可能再次调用本函数（crc 的巡检就叠在里面），
        // 而那层内层调用会重写同一份缓冲，外层循环正在按 cursor 消费它。
        char chunk[4096];
        while (keep_going)
        {
            const long got = syscall(SYS_read, fd, chunk, sizeof(chunk));
            if (got < 0)
            {
                if (errno == EINTR)
                    continue;
                read_failed = true;
                break;
            }
            if (got == 0)
                break;

            const char *cursor = chunk;
            const char *const end = chunk + got;
            while (keep_going)
            {
                const char *newline = static_cast<const char *>(
                    memchr(cursor, '\n', static_cast<size_t>(end - cursor)));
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

        // maps 正常以换行结束，但不依赖这一点：尾部半行也要处理。
        if (keep_going && line_length > 0)
            flush_line();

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
            return nullptr;
        const char *name = strrchr(path, '/');
        return name == nullptr ? path : name + 1;
    }

    std::string strip_deleted_suffix(const char *path)
    {
        std::string value = path != nullptr ? path : "";
        if (value.size() > kDeletedSuffixLength &&
            value.compare(value.size() - kDeletedSuffixLength, kDeletedSuffixLength,
                          kDeletedSuffix) == 0)
        {
            value.resize(value.size() - kDeletedSuffixLength);
        }
        return value;
    }

    bool path_has_shared_object_suffix(const char *path)
    {
        if (path == nullptr)
            return false;

        const char *dot = strstr(path, ".so");
        if (dot == nullptr)
            return false;

        const char *cursor = dot + 3;
        if (*cursor == '\0')
            return true; // foo.so
        if (*cursor != '.')
            return false; // ".so" 只是文件名的一部分

        // foo.so.1 / foo.so.1.2：只接受数字与点。
        for (++cursor; *cursor != '\0'; ++cursor)
        {
            if ((*cursor < '0' || *cursor > '9') && *cursor != '.')
                return false;
        }
        return true;
    }

    bool is_system_library_path(const char *path)
    {
        if (path == nullptr || path[0] != '/')
            return false;

        static const char *const kSystemPrefixes[] = {
            "/apex/", "/system/", "/system_ext/", "/vendor/", "/product/",
            "/odm/", "/oem/", "/bionic/", "/data/asan/", "/data/nativetest/",
            "/data/nativetest64/", "/data/local/tmp/", "/sbin/", "/bin/",
            "/lib/", "/lib64/", "/usr/lib/", "/usr/lib64/",
        };
        for (const char *prefix : kSystemPrefixes)
        {
            if (strncmp(path, prefix, strlen(prefix)) == 0)
                return true;
        }
        return false;
    }

    bool is_app_so_path(const char *path)
    {
        if (path == nullptr || path[0] != '/')
            return false; // 解析成绝对路径之后才能判断

        // 线程局部：本函数会被 dlopen 入口回调调用（见 record_pending_load），
        // 那里跑在发起加载的线程上，栈可能很小（AGENTS_MEMORY §5.4）。
        thread_local char normalized[PATH_MAX];
        strip_deleted_into(path, normalized, sizeof(normalized));
        if (normalized[0] == '\0')
            return false;
        if (!path_has_shared_object_suffix(normalized))
            return false;
        if (is_system_library_path(normalized))
            return false;
        if (is_framework_owned_directory(normalized))
            return false;
        if (is_injected_library_name(basename_of(normalized)))
            return false;
        return true;
    }

    bool is_worth_scanning(const char *requested_path)
    {
        if (requested_path == nullptr || requested_path[0] == '\0')
            return false;

        const char *name = basename_of(requested_path);
        if (name == nullptr || name[0] == '\0' || !path_has_shared_object_suffix(name))
            return false; // .apk / 资源文件 / 非共享库
        if (is_injected_library_name(name))
            return false;
        if (requested_path[0] != '/')
            return true; // 裸名交给 linker，真实路径以 maps 为准

        // 同上：也会在 dlopen 入口回调里执行。
        thread_local char normalized[PATH_MAX];
        strip_deleted_into(requested_path, normalized, sizeof(normalized));
        if (is_system_library_path(normalized) || is_framework_owned_directory(normalized))
            return false;
        return true;
    }

    bool query_memory_range(uintptr_t address, size_t length, MemoryRangeState *state)
    {
        if (state == nullptr || length == 0 || address == 0)
            return false;

        const uintptr_t end = address + length;
        if (end <= address)
            return false; // 溢出

        uintptr_t cursor = address;
        bool covered = true;
        bool all_executable = true;
        bool all_readable = true;

        const bool maps_ok = for_each_maps_entry([&](const MapsEntry &entry)
                                                 {
        if (entry.end <= cursor) return true;
        if (entry.start > cursor) {
            // 中间有空洞：区间没有被完整映射，mprotect 也不会成功。
            covered = false;
            return false;
        }
        if (!perm_executable(entry.perm)) all_executable = false;
        if (!perm_readable(entry.perm)) all_readable = false;
        cursor = std::min(entry.end, end);
        return cursor < end; });

        if (!maps_ok)
            return false;

        *state = MemoryRangeState{};
        state->fully_mapped = covered && cursor >= end;
        state->all_executable = state->fully_mapped && all_executable;
        state->all_readable = state->fully_mapped && all_readable;
        return true;
    }

    // ---------------------------------------------------------------------------
    // 当前可执行区间
    // ---------------------------------------------------------------------------

    bool collect_exec_maps_ranges(const std::string &file_path, std::vector<ExecRange> *out)
    {
        if (out == nullptr)
            return false;

        char wanted[PATH_MAX];
        strip_deleted_into(file_path.c_str(), wanted, sizeof(wanted));
        if (wanted[0] == '\0')
            return true;

        return for_each_maps_entry([&](const MapsEntry &entry)
                                   {
        // 扫描器要直接读内存：只接受现在就可读可执行的映射。
        if (entry.path[0] == '\0' || !perm_readable(entry.perm) || !perm_executable(entry.perm)) {
            return true;
        }
        char mapped[PATH_MAX];
        strip_deleted_into(entry.path, mapped, sizeof(mapped));
        if (strcmp(mapped, wanted) != 0) return true;
        out->push_back(ExecRange{entry.start, entry.end});
        return true; });
    }

    void collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                 const void *phdr, size_t phnum,
                                 std::vector<ExecRange> *out)
    {
        if (out == nullptr || phdr == nullptr || phnum == 0)
            return;

        if (path == nullptr || path[0] != '/')
            return;

        std::vector<ExecRange> maps_ranges;
        if (!collect_exec_maps_ranges(std::string(path), &maps_ranges))
        {
            // 无法证明内存可读时宁可不扫，也不冒 SIGSEGV 的风险。
            LOGW("syscall scan: /proc/self/maps unavailable; skip scanning %s", path);
            return;
        }
        if (maps_ranges.empty())
            return;

        const auto *headers = static_cast<const ElfW(Phdr) *>(phdr);
        for (size_t i = 0; i < phnum; ++i)
        {
            const ElfW(Phdr) &p = headers[i];
            if (p.p_type != PT_LOAD || (p.p_flags & PF_X) == 0 || p.p_memsz == 0)
                continue;

            const uint64_t vaddr = static_cast<uint64_t>(p.p_vaddr);
            const uint64_t memsz = static_cast<uint64_t>(p.p_memsz);
            if (vaddr > UINTPTR_MAX - load_bias ||
                memsz > UINTPTR_MAX - (load_bias + static_cast<uintptr_t>(vaddr)))
            {
                // 回绕后的区间会指向任意地址，宁可漏扫。
                LOGW("syscall scan: %s has a wrapped PT_LOAD segment; skip", path);
                continue;
            }

            const uintptr_t elf_start = load_bias + static_cast<uintptr_t>(vaddr);
            const uintptr_t elf_end = elf_start + static_cast<uintptr_t>(memsz);
            for (const ExecRange &mapping : maps_ranges)
            {
                if (!ranges_overlap(elf_start, elf_end, mapping.start, mapping.end))
                    continue;
                const uintptr_t start = std::max(elf_start, mapping.start);
                const uintptr_t end = std::min(elf_end, mapping.end);
                if (start < end)
                    out->push_back(ExecRange{start, end});
            }
        }
    }

    bool collect_loaded_library_ranges(const std::string &path, std::vector<ExecRange> *out)
    {
        if (out == nullptr)
            return false;
        out->clear();

        char wanted[PATH_MAX];
        strip_deleted_into(path.c_str(), wanted, sizeof(wanted));
        if (wanted[0] == '\0')
            return false;

        LibraryMatch match;
        if (find_library_match(path, &match, true))
            collect_exec_elf_ranges(wanted, match.bias, match.phdr, match.phnum, out);

        if (out->empty())
        {
            // linker 报告的路径可能与我们解析的完全不同（namespace / symlink）：
            // maps 的 r+x 映射本身就是安全可读的可执行内存，直接扫它。
            if (!collect_exec_maps_ranges(wanted, out))
                return false;
        }
        return !out->empty();
    }

    bool is_library_linked(const std::string &path)
    {
        // 轮询路径（2ms 一次）：不打日志、不解析段。
        return find_library_match(path, nullptr, false);
    }

    bool collect_main_executable_ranges(std::string *path, std::vector<ExecRange> *out)
    {
        if (out == nullptr)
            return false;

        MainLookup lookup;
        dl_iterate_phdr(main_phdr_callback, &lookup);
        if (!lookup.found)
        {
            LOGW("syscall scan: main executable is not in dl_iterate_phdr");
            return false;
        }

        // bias != 0：PIE 主程序，load bias 落在 offset 0 的映射里，可反查路径。
        // bias == 0：非 PIE，地址 0 没法反查，退回 /proc/self/exe。
        char executable[PATH_MAX] = {};
        if (lookup.bias != 0)
            resolve_containing_path(lookup.bias, executable, sizeof(executable));
        if (executable[0] == '\0')
            read_self_exe(executable, sizeof(executable));

        // 系统进程（app_process / linker64）的 main executable 不属于“直接启动的
        // 应用 ELF”。用 linker64 加载 PROGRAM 时第一项仍是 linker64，只能跳过。
        if (executable[0] == '\0' || is_system_library_path(executable))
            return false;

        collect_exec_elf_ranges(executable, lookup.bias, lookup.phdr, lookup.phnum, out);
        if (path != nullptr)
            *path = executable;
        return true;
    }

    // ---------------------------------------------------------------------------
    // 标志
    // ---------------------------------------------------------------------------

    std::atomic<bool> all_executive_mem_syscall_hook{false};

    namespace
    {
        std::atomic<ExecMemHookInstaller> g_exec_mem_hook_installer{nullptr};

        struct ScanContext
        {
            SyscallSiteVisitor visitor = nullptr;
            int count = 0;
            bool aborted = false;
        };

        bool scan_callback(const char *path, int syscall_number, void *site, void *userdata)
        {
            auto *context = static_cast<ScanContext *>(userdata);
            ++context->count;
            if (context->visitor != nullptr && !context->visitor(path, syscall_number, site))
            {
                context->aborted = true;
                return false;
            }
            return true;
        }

        // 已扫描文件去重：只有解析出可执行区间之后才标记，否则库刚 dlopen 返回、
        // 还没进 dl_iterate_phdr 时会被永久漏扫。
        std::mutex g_scanned_mutex;
        std::unordered_set<std::string> g_scanned_files;

        bool claim_scan_target(const std::string &path)
        {
            std::lock_guard<std::mutex> lock(g_scanned_mutex);
            return g_scanned_files.insert(path).second;
        }

        void release_scan_target(const std::string &path)
        {
            std::lock_guard<std::mutex> lock(g_scanned_mutex);
            g_scanned_files.erase(path);
        }

        int scan_library_exec_ranges(const std::string &path, SyscallSiteVisitor visitor,
                                     bool *found)
        {
            if (found != nullptr)
                *found = false;
            if (visitor == nullptr)
                return 0;

            std::vector<ExecRange> ranges;
            if (!collect_loaded_library_ranges(path, &ranges))
            {
                LOGW("syscall scan: %s: no readable executable range resolved "
                     "(not linker-visible and no r+x mapping in /proc/self/maps)",
                     path.c_str());
                return 0;
            }
            if (found != nullptr)
                *found = true;
            return scan_ranges(path.c_str(), ranges, visitor);
        }

    } // namespace

    void set_all_executive_mem_syscall_hook(bool enabled)
    {
        all_executive_mem_syscall_hook.store(enabled, std::memory_order_release);

        // 打开监听时才补装 mprotect hook（默认进程里根本不存在）。安装失败不影响
        // 标志本身，下次 set(true) 会再试。
        if (enabled)
        {
            // 补登记 226：hook_syscall_site 只给位图里有的号装站点，不补登记就等于
            // svc 级监听永远收不到 mprotect。
            mark_syscall_intercepted(static_cast<int>(__NR_mprotect));

            ExecMemHookInstaller installer =
                g_exec_mem_hook_installer.load(std::memory_order_acquire);
            if (installer != nullptr)
                installer();
        }
    }

    void set_exec_mem_hook_installer(ExecMemHookInstaller installer)
    {
        g_exec_mem_hook_installer.store(installer, std::memory_order_release);
    }

    bool is_all_executive_mem_syscall_hook_enabled()
    {
        return all_executive_mem_syscall_hook.load(std::memory_order_acquire);
    }

    void load_all_executive_mem_syscall_hook_from_env()
    {
        const char *value = getenv("BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK");
        if (value == nullptr || value[0] == '\0')
            return;
        set_all_executive_mem_syscall_hook(strcmp(value, "1") == 0 ||
                                           strcasecmp(value, "true") == 0 ||
                                           strcasecmp(value, "on") == 0 ||
                                           strcasecmp(value, "yes") == 0);
    }

    // ---------------------------------------------------------------------------
    // 安全读取 / 补丁前置校验
    // ---------------------------------------------------------------------------

    size_t read_self_memory(uintptr_t address, void *out, size_t size)
    {
        if (out == nullptr || size == 0 || address == 0)
            return 0;

        struct iovec local;
        struct iovec remote;
        local.iov_base = out;
        local.iov_len = size;
        remote.iov_base = reinterpret_cast<void *>(address);
        remote.iov_len = size;

        // raw syscall：crc 模块 hook 了 libc 的 process_vm_readv 并在 pid == self 时
        // 返回自己的数据，走 libc 会读到被替换的字节。
        const long copied = syscall(__NR_process_vm_readv, getpid(),
                                    &local, 1UL, &remote, 1UL, 0UL);
        if (copied <= 0)
            return 0;
        return static_cast<size_t>(copied) > size ? size : static_cast<size_t>(copied);
    }

    size_t page_size_bytes()
    {
        static const size_t size = []
        {
            const long value = sysconf(_SC_PAGESIZE);
            return value > 0 ? static_cast<size_t>(value) : 4096u;
        }();
        return size;
    }

    bool is_syscall_instruction(uintptr_t address)
    {
        uint32_t insn = 0;
        return read_self_memory(address, &insn, sizeof(insn)) == sizeof(insn) &&
               insn == 0xD4000001u;
    }

    bool prepare_code_page_for_patch(uintptr_t address)
    {
        const size_t page = page_size_bytes();
        const uintptr_t page_base = address & ~(uintptr_t)(page - 1);
        const uintptr_t page_end = page_base + page;
        if (page_end <= page_base)
            return false;

        bool patchable = false;
        int prot = 0;
        for_each_maps_entry([&](const MapsEntry &entry)
        {
            if (page_base < entry.start || page_base >= entry.end)
                return true;
            // 页跨两个映射时 mprotect 会被内核拆开，直接放弃这个站点。
            if (page_end > entry.end)
            {
                patchable = false;
                return false;
            }
            patchable = perm_readable(entry.perm) && perm_executable(entry.perm);
            prot = 0;
            if (perm_readable(entry.perm)) prot |= PROT_READ;
            if (perm_has(entry.perm, 'w')) prot |= PROT_WRITE;
            if (perm_executable(entry.perm)) prot |= PROT_EXEC;
            return false; });
        if (!patchable || prot == 0)
            return false;

        // 预演 Dobby 的页操作：加得上写权限、还能恢复原权限，才交给它。
        // 用 raw syscall，避免绕回本模块自己的 mprotect hook。
        if (syscall(__NR_mprotect, page_base, page, prot | PROT_WRITE) != 0)
            return false;
        if (syscall(__NR_mprotect, page_base, page, prot) != 0)
        {
            // 恢复失败比不装更糟：页面会留在可写可执行状态。
            LOGE("syscall scan: failed to restore protection at %p: errno=%d",
                 reinterpret_cast<void *>(page_base), errno);
            return false;
        }
        return true;
    }

    namespace
    {
        // 单页权限查询：页完整落在一个映射里才返回 true。
        bool single_page_protection(uintptr_t page_base, size_t page, int *protection)
        {
            if (protection == nullptr)
                return false;
            const uintptr_t page_end = page_base + page;
            if (page_end <= page_base)
                return false;

            bool found = false;
            int prot = 0;
            for_each_maps_entry([&](const MapsEntry &entry)
            {
                if (page_base < entry.start || page_base >= entry.end)
                    return true;
                // 页跨两个映射时权限不是一个整体，放弃这一页。
                if (page_end > entry.end)
                    return false;
                found = true;
                prot = 0;
                if (perm_readable(entry.perm)) prot |= PROT_READ;
                if (perm_has(entry.perm, 'w')) prot |= PROT_WRITE;
                if (perm_executable(entry.perm)) prot |= PROT_EXEC;
                return false; });

            if (!found || prot == 0)
                return false;
            *protection = prot;
            return true;
        }
    } // namespace

    size_t capture_code_pages(uintptr_t address, size_t length,
                              CodePageProtection *out, size_t capacity)
    {
        if (address == 0 || length == 0 || out == nullptr || capacity == 0)
            return 0;

        const size_t page = page_size_bytes();
        if (page == 0 || (page & (page - 1)) != 0)
            return 0;

        const uintptr_t first_page = address & ~(uintptr_t)(page - 1);
        const uintptr_t last_offset = length - 1;
        if (address > UINTPTR_MAX - last_offset)
            return 0;
        const uintptr_t last_page = (address + last_offset) & ~(uintptr_t)(page - 1);

        size_t captured = 0;
        for (uintptr_t current = first_page; captured < capacity; current += page)
        {
            int prot = 0;
            if (single_page_protection(current, page, &prot))
            {
                out[captured].page = current;
                out[captured].protection = prot;
                ++captured;
            }
            if (current >= last_page)
                break;
        }
        return captured;
    }

    void restore_code_pages(const CodePageProtection *pages, size_t count)
    {
        if (pages == nullptr)
            return;
        const size_t page = page_size_bytes();
        for (size_t i = 0; i < count; ++i)
        {
            // 原本就不可写的页（普通代码段）：Dobby 留下的 r-x 正是原样，不必再动。
            if ((pages[i].protection & PROT_WRITE) == 0)
                continue;
            if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0)
            {
                LOGE("syscall scan: failed to restore write permission at %p: errno=%d",
                     reinterpret_cast<void *>(pages[i].page), errno);
            }
        }
    }

    void restore_code_pages_strict(const CodePageProtection *pages, size_t count)
    {
        if (pages == nullptr)
            return;
        const size_t page = page_size_bytes();
        for (size_t i = 0; i < count; ++i)
        {
            // 无条件恢复：ShadowHook 的 arm64 补丁把普通代码段（原 r-x）也留在
            // rwxp，不 mprotect 回去的话 /proc/self/maps 里的 libc 代码页就是
            // 「可写可执行」。protection 由 capture 时从 maps 读出，可信。
            if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0)
            {
                LOGE("syscall scan: failed to restore protection at %p: errno=%d",
                     reinterpret_cast<void *>(pages[i].page), errno);
            }
        }
    }

    // ---------------------------------------------------------------------------
    // 区间扫描
    // ---------------------------------------------------------------------------

    namespace
    {
        // 一次安全拷贝的窗口：够大摊薄 syscall 开销，又能被 unmap 及时打断。
        constexpr size_t kScanChunk = 64u * 1024u;
        // 站点可能落在块边界上，每块往前多读 16 条指令用于 x8 回溯。
        constexpr size_t kScanLookBehind = 64u;
    } // namespace

    int scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                          SyscallSiteVisitor visitor, bool *aborted, bool require_executable)
    {
        if (aborted != nullptr)
            *aborted = false;
        if (start >= end || visitor == nullptr)
            return 0;

        const char *origin = source != nullptr ? source : "?";

        // fail-closed：证明不了“整段可读（且要求时可执行）”就一个站点都不扫。
        MemoryRangeState state;
        if (!query_memory_range(start, end - start, &state) || !state.fully_mapped ||
            !state.all_readable || (require_executable && !state.all_executable))
        {
            LOGW("syscall scan: skip [%p, %p) from %s (mapped=%d readable=%d executable=%d)",
                 reinterpret_cast<void *>(start), reinterpret_cast<void *>(end), origin,
                 state.fully_mapped, state.all_readable, state.all_executable);
            return 0;
        }

        uintptr_t cursor = start;
        if ((cursor & 3u) != 0)
        {
            if (cursor > UINTPTR_MAX - 3u)
                return 0;
            cursor = (cursor + 3u) & ~(uintptr_t)3u;
        }
        if (cursor >= end)
            return 0;

        // 线程局部的指令缓冲：热路径不重复分配，读取也不会因为目标页消失而崩。
        static thread_local std::vector<uint32_t> staging;
        constexpr size_t kStagingWords = (kScanChunk + kScanLookBehind) / sizeof(uint32_t);
        if (staging.size() < kStagingWords)
            staging.resize(kStagingWords);

        ScanContext context;
        context.visitor = visitor;

        while (cursor < end)
        {
            const uintptr_t behind =
                (cursor - start >= kScanLookBehind) ? cursor - kScanLookBehind : cursor;
            const uintptr_t hi = (end - cursor <= kScanChunk) ? end : cursor + kScanChunk;
            const size_t want = static_cast<size_t>(hi - behind);

            const size_t copied = read_self_memory(behind, staging.data(), want);
            if (copied >= sizeof(uint32_t))
            {
                const uintptr_t readable_end = behind + copied;
                const uintptr_t scan_end = std::min(hi, readable_end);
                const size_t first = static_cast<size_t>((cursor - behind) / sizeof(uint32_t));
                const size_t limit = static_cast<size_t>((scan_end - behind) / sizeof(uint32_t));
                if (limit > first)
                {
                    SvcCodeBuffer buffer;
                    buffer.insns = staging.data();
                    buffer.count = copied / sizeof(uint32_t);
                    buffer.base = behind;
                    search_syscall_buffer(&buffer, first, limit, origin, scan_callback, &context);
                    if (context.aborted)
                        break;
                }
            }
            // 整块读不到（已被 unmap）：跳过继续，不当作失败。
            cursor = hi;
        }

        if (aborted != nullptr)
            *aborted = context.aborted;
        return context.count;
    }

    int scan_exec_ranges(const char *source, const std::vector<ExecRange> &ranges,
                         SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr)
            return 0;
        return scan_ranges(source, ranges, visitor);
    }

    // ---------------------------------------------------------------------------
    // 加载处理
    // ---------------------------------------------------------------------------

    int scan_loaded_library(const char *requested_path, SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr || !is_worth_scanning(requested_path))
            return 0;

        const char *requested_name = basename_of(requested_path);
        if (requested_name == nullptr || requested_name[0] == '\0')
            return 0;

        // dlopen 的入参可能是相对路径 / 软链接，真实映射路径以 maps 为准。
        std::vector<std::string> candidates;
        for_each_maps_entry([&](const MapsEntry &entry)
                            {
        if (entry.path[0] == '\0' || !is_app_so_path(entry.path)) return true;

        char mapped[PATH_MAX];
        strip_deleted_into(entry.path, mapped, sizeof(mapped));
        if (strcmp(basename_of(mapped), requested_name) != 0) return true;

        if (std::find(candidates.begin(), candidates.end(), mapped) == candidates.end()) {
            candidates.emplace_back(mapped);
        }
        return true; });

        if (candidates.empty() && requested_path[0] == '/' && is_app_so_path(requested_path))
            candidates.push_back(strip_deleted_suffix(requested_path));

        if (candidates.empty())
        {
            LOGW("syscall scan: request %s: no matching application SO in /proc/self/maps "
                 "(basename mismatch, already unloaded, or filtered as a system/framework path)",
                 requested_path);
            return 0;
        }

        int scanned = 0;
        for (const std::string &path : candidates)
        {
            if (!claim_scan_target(path))
                continue;

            bool found = false;
            scan_library_exec_ranges(path, visitor, &found);
            if (!found)
            {
                // 还没进 dl_iterate_phdr / 还看不到执行映射：释放标记，下次重试。
                release_scan_target(path);
                continue;
            }
            ++scanned;
        }
        return scanned;
    }

    int scan_main_executable(SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr)
            return 0;

        std::string path;
        std::vector<ExecRange> ranges;
        if (!collect_main_executable_ranges(&path, &ranges))
            return 0;

        return scan_ranges(path.c_str(), ranges, visitor);
    }

    // ---------------------------------------------------------------------------
    // 进程类型判定 / Virtual Android Application 记录
    // ---------------------------------------------------------------------------

    bool is_android_java_process()
    {
        bool found = false;
        for_each_maps_entry([&](const MapsEntry &entry)
                            {
        if (entry.path[0] == '\0') return true;
        if (strstr(entry.path, "/libart.so") != nullptr ||
            strstr(entry.path, "/libandroid_runtime.so") != nullptr) {
            found = true;
            return false;
        }
        return true; });
        return found;
    }

    int record_virtual_application_libraries(SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr)
            return 0;

        std::unordered_set<std::string> libraries;
        for_each_maps_entry([&](const MapsEntry &entry)
                            {
        if (entry.path[0] != '\0' && is_app_so_path(entry.path)) {
            libraries.insert(strip_deleted_suffix(entry.path));
        }
        return true; });

        int scanned = 0;
        for (const std::string &path : libraries)
        {
            if (!is_library_linked(path))
                continue;
            scanned += scan_loaded_library(path.c_str(), visitor);
        }
        return scanned;
    }

} // namespace box::syscall_hook

extern "C" void box_vm_set_all_executive_mem_syscall_hook(bool enabled)
{
    box::syscall_hook::set_all_executive_mem_syscall_hook(enabled);
}

extern "C" int box_vm_is_all_executive_mem_syscall_hook_enabled(void)
{
    return box::syscall_hook::is_all_executive_mem_syscall_hook_enabled() ? 1 : 0;
}
