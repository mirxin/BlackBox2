#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <string>
#include <unordered_set>
#include <vector>

#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include "../config/config.h"
#include "../log.h"
#include "BinarySyscallFinder.h"

namespace box
{
    namespace
    {
        constexpr size_t kMapsLineSize = PATH_MAX + 128;
        constexpr char kDeletedSuffix[] = " (deleted)";
        constexpr size_t kDeletedSuffixLength = sizeof(kDeletedSuffix) - 1;

        // 一次安全拷贝的窗口：够大摊薄 syscall 开销，又能被 unmap 及时打断。
        constexpr size_t kScanChunk = 64u * 1024u;

        // 站点可能落在块边界上，每块往前多读 16 条指令用于 x8 回溯。
        constexpr size_t kScanLookBehind = 64u;

        bool perm_has(const char *perm, char flag) { return strchr(perm, flag) != nullptr; }
        bool perm_readable(const char *perm) { return perm_has(perm, 'r'); }
        bool perm_executable(const char *perm) { return perm_has(perm, 'x'); }

        bool ranges_overlap(uintptr_t a_start, uintptr_t a_end,
                            uintptr_t b_start, uintptr_t b_end)
        {
            return a_start < b_end && b_start < a_end;
        }

        bool parse_maps_line(const char *line, Syscall::MapsEntry *entry)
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

        // 热路径（Dobby 回调 / dlopen 入口）不分配堆内存，写入调用方缓冲。
        const char *strip_deleted_into(const char *path, char *out, size_t size)
        {
            if (out == nullptr || size == 0)
                return "";
            const char *source = path != nullptr ? path : "";
            const size_t length = strnlen(source, size - 1);
            memcpy(out, source, length);
            out[length] = '\0';
            if (length > kDeletedSuffixLength &&
                strcmp(out + length - kDeletedSuffixLength, kDeletedSuffix) == 0)
            {
                out[length - kDeletedSuffixLength] = '\0';
            }
            return out;
        }

        bool is_injected_library_name(const char *name)
        {
            return Config::is_self_library(name);
        }

        bool is_framework_owned_directory(const char *path)
        {
            return Config::is_owned_directory(path);
        }

        size_t compute_page_size()
        {
            const long value = sysconf(_SC_PAGESIZE);
            return value > 0 ? static_cast<size_t>(value) : 4096u;
        }

        int scan_ranges(const char *source, const std::vector<Syscall::ExecRange> &ranges,
                        Syscall::SyscallSiteVisitor visitor)
        {
            int total = 0;
            bool aborted = false;
            for (const Syscall::ExecRange &range : ranges)
            {
                total += Syscall::scan_memory_range(source, range.start, range.end, visitor,
                                                    &aborted);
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
            const char *wanted = nullptr;
            const char *wanted_name = nullptr;
            LibraryMatch exact;
            LibraryMatch by_name;
            bool name_seen = false;
            bool name_ambiguous = false;
        };

        int library_callback(struct dl_phdr_info *info, size_t, void *data)
        {
            LibraryQuery *query = static_cast<LibraryQuery *>(data);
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
                return 1;
            }

            // 完整路径不同（相对路径 / 软链接）时按 basename 兜底，但要求唯一。
            if (strcmp(Syscall::basename_of(name), query->wanted_name) == 0)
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
            query.wanted_name = Syscall::basename_of(wanted);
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
        // maps 遍历上下文
        // ---------------------------------------------------------------------------

        struct ResolvePathContext
        {
            uintptr_t address = 0;
            char *out = nullptr;
            size_t size = 0;
        };

        // 找包含 address 的映射（要求 file offset == 0，即 ELF 头那一页）。
        bool visit_containing_entry(const Syscall::MapsEntry &entry, void *context)
        {
            ResolvePathContext *ctx = static_cast<ResolvePathContext *>(context);
            if (ctx->address < entry.start || ctx->address >= entry.end)
                return true;
            // address 只可能落在一条映射里；命中但不是 ELF 头映射说明是模块中段。
            if (entry.offset != 0 || entry.path[0] == '\0')
                return false;
            strip_deleted_into(entry.path, ctx->out, ctx->size);
            return false;
        }

        struct QueryRangeContext
        {
            uintptr_t cursor = 0;
            uintptr_t end = 0;
            bool covered = true;
            bool all_executable = true;
            bool all_readable = true;
        };

        bool visit_query_range_entry(const Syscall::MapsEntry &entry, void *context)
        {
            QueryRangeContext *ctx = static_cast<QueryRangeContext *>(context);
            if (entry.end <= ctx->cursor)
                return true;
            if (entry.start > ctx->cursor)
            {
                // 中间有空洞：区间没有被完整映射，mprotect 也不会成功。
                ctx->covered = false;
                return false;
            }
            if (!perm_executable(entry.perm))
                ctx->all_executable = false;
            if (!perm_readable(entry.perm))
                ctx->all_readable = false;
            ctx->cursor = std::min(entry.end, ctx->end);
            return ctx->cursor < ctx->end;
        }

        struct CollectMapsRangeContext
        {
            const char *wanted = nullptr;
            std::vector<Syscall::ExecRange> *out = nullptr;
        };

        bool visit_collect_maps_range(const Syscall::MapsEntry &entry, void *context)
        {
            CollectMapsRangeContext *ctx = static_cast<CollectMapsRangeContext *>(context);
            // 扫描器要直接读内存：只接受现在就可读可执行的映射。
            if (entry.path[0] == '\0' || !perm_readable(entry.perm) ||
                !perm_executable(entry.perm))
            {
                return true;
            }
            char mapped[PATH_MAX];
            strip_deleted_into(entry.path, mapped, sizeof(mapped));
            if (strcmp(mapped, ctx->wanted) != 0)
                return true;
            ctx->out->push_back(Syscall::ExecRange{entry.start, entry.end});
            return true;
        }

        struct PageProtectionContext
        {
            uintptr_t page_base = 0;
            uintptr_t page_end = 0;
            bool found = false;
            bool patchable = false;
            int protection = 0;
        };

        void fill_protection(PageProtectionContext *ctx, const char *perm)
        {
            ctx->protection = 0;
            if (perm_readable(perm))
                ctx->protection |= PROT_READ;
            if (perm_has(perm, 'w'))
                ctx->protection |= PROT_WRITE;
            if (perm_executable(perm))
                ctx->protection |= PROT_EXEC;
        }

        bool visit_prepare_page(const Syscall::MapsEntry &entry, void *context)
        {
            PageProtectionContext *ctx = static_cast<PageProtectionContext *>(context);
            if (ctx->page_base < entry.start || ctx->page_base >= entry.end)
                return true;
            // 页跨两个映射时 mprotect 会被内核拆开，直接放弃这个站点。
            if (ctx->page_end > entry.end)
            {
                ctx->patchable = false;
                return false;
            }
            ctx->patchable = perm_readable(entry.perm) && perm_executable(entry.perm);
            fill_protection(ctx, entry.perm);
            return false;
        }

        bool visit_single_page(const Syscall::MapsEntry &entry, void *context)
        {
            PageProtectionContext *ctx = static_cast<PageProtectionContext *>(context);
            if (ctx->page_base < entry.start || ctx->page_base >= entry.end)
                return true;
            // 页跨两个映射时权限不是一个整体，放弃这一页。
            if (ctx->page_end > entry.end)
                return false;
            ctx->found = true;
            fill_protection(ctx, entry.perm);
            return false;
        }

        struct CandidateContext
        {
            const char *requested_name = nullptr;
            std::vector<std::string> *candidates = nullptr;
        };

        bool visit_candidate_entry(const Syscall::MapsEntry &entry, void *context)
        {
            CandidateContext *ctx = static_cast<CandidateContext *>(context);
            if (entry.path[0] == '\0' || !Syscall::is_app_so_path(entry.path))
                return true;

            char mapped[PATH_MAX];
            strip_deleted_into(entry.path, mapped, sizeof(mapped));
            if (strcmp(Syscall::basename_of(mapped), ctx->requested_name) != 0)
                return true;

            if (std::find(ctx->candidates->begin(), ctx->candidates->end(), mapped) ==
                ctx->candidates->end())
            {
                ctx->candidates->emplace_back(mapped);
            }
            return true;
        }

        struct JavaProcessContext
        {
            bool found = false;
        };

        bool visit_java_process_entry(const Syscall::MapsEntry &entry, void *context)
        {
            JavaProcessContext *ctx = static_cast<JavaProcessContext *>(context);
            if (entry.path[0] == '\0')
                return true;
            if (strstr(entry.path, "/libart.so") != nullptr ||
                strstr(entry.path, "/libandroid_runtime.so") != nullptr)
            {
                ctx->found = true;
                return false;
            }
            return true;
        }

        struct LibraryCollectContext
        {
            std::unordered_set<std::string> *libraries = nullptr;
        };

        bool visit_library_entry(const Syscall::MapsEntry &entry, void *context)
        {
            LibraryCollectContext *ctx = static_cast<LibraryCollectContext *>(context);
            if (entry.path[0] != '\0' && Syscall::is_app_so_path(entry.path))
                ctx->libraries->insert(Syscall::strip_deleted_suffix(entry.path));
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

        struct MainLookup
        {
            uintptr_t bias = 0;
            const void *phdr = nullptr;
            size_t phnum = 0;
            bool found = false;
        };

        int main_phdr_callback(struct dl_phdr_info *info, size_t, void *data)
        {
            MainLookup *lookup = static_cast<MainLookup *>(data);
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

        // ---------------------------------------------------------------------------
        // maps 行缓冲
        // ---------------------------------------------------------------------------

        struct MapsLineBuffer
        {
            char *data = nullptr;
            size_t capacity = 0;
            size_t length = 0;
            bool truncated = false; // 超长行整体丢弃，等换行再复位

            void append(const char *chunk, size_t size)
            {
                if (truncated || size == 0)
                    return;
                const size_t room = capacity - 1 - length;
                if (size > room)
                {
                    memcpy(data + length, chunk, room);
                    length += room;
                    truncated = true;
                    return;
                }
                memcpy(data + length, chunk, size);
                length += size;
            }

            bool flush(Syscall::MapsVisitor visit, void *context)
            {
                bool want_more = true;
                if (!truncated && length > 0)
                {
                    data[length] = '\0';
                    Syscall::MapsEntry entry;
                    if (parse_maps_line(data, &entry))
                        want_more = visit(entry, context);
                }
                length = 0;
                truncated = false;
                return want_more;
            }
        };

        // ---------------------------------------------------------------------------
        // 扫描 / 去重
        // ---------------------------------------------------------------------------

        struct ScanContext
        {
            Syscall::SyscallSiteVisitor visitor = nullptr;
            int count = 0;
            bool aborted = false;
        };

        bool scan_callback(const char *path, int syscall_number, void *site, void *userdata)
        {
            ScanContext *context = static_cast<ScanContext *>(userdata);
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

        int scan_library_exec_ranges(const std::string &path,
                                     Syscall::SyscallSiteVisitor visitor, bool *found)
        {
            if (found != nullptr)
                *found = false;
            if (visitor == nullptr)
                return 0;

            std::vector<Syscall::ExecRange> ranges;
            if (!Syscall::collect_loaded_library_ranges(path, &ranges))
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

    std::mutex &Syscall::patch_mutex()
    {
        static std::mutex mutex;
        return mutex;
    }

    bool Syscall::for_each_maps_entry(MapsVisitor visit, void *context)
    {
        if (visit == nullptr)
            return false;

        const int fd = static_cast<int>(
            syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
        if (fd < 0)
        {
            LOGE("syscall scan: unable to open /proc/self/maps: errno=%d", errno);
            return false;
        }

        // 线程局部：本函数会被 dlopen 入口回调 / 后台扫描线程调用，调用方栈可能很小。
        // 回调里可能再进本函数，内层返回后外层从 0 重新 append，内层内容被完整覆盖。
        thread_local char line[kMapsLineSize];
        MapsLineBuffer buffer;
        buffer.data = line;
        buffer.capacity = sizeof(line);

        bool keep_going = true;
        bool read_failed = false;

        // chunk 必须留在栈上：回调里可能再次调用本函数，内层会重写同一份缓冲，
        // 而外层循环正按 cursor 消费它。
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
                    buffer.append(cursor, static_cast<size_t>(end - cursor));
                    break;
                }
                buffer.append(cursor, static_cast<size_t>(newline - cursor));
                keep_going = buffer.flush(visit, context);
                cursor = newline + 1;
            }
        }

        // maps 正常以换行结束，但不依赖这一点：尾部半行也要处理。
        if (keep_going && buffer.length > 0)
            buffer.flush(visit, context);

        syscall(SYS_close, fd);

        if (read_failed)
        {
            LOGE("syscall scan: unable to read /proc/self/maps: errno=%d", errno);
            return false;
        }
        return true;
    }

    const char *Syscall::basename_of(const char *path)
    {
        if (path == nullptr)
            return nullptr;
        const char *name = strrchr(path, '/');
        return name == nullptr ? path : name + 1;
    }

    std::string Syscall::strip_deleted_suffix(const char *path)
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

    bool Syscall::path_has_shared_object_suffix(const char *path)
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

    bool Syscall::is_system_library_path(const char *path)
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

    bool Syscall::is_app_so_path(const char *path)
    {
        if (path == nullptr || path[0] != '/')
            return false; // 解析成绝对路径之后才能判断

        // 线程局部：本函数会被 dlopen 入口回调调用，那里栈可能很小。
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

    bool Syscall::is_worth_scanning(const char *requested_path)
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

        thread_local char normalized[PATH_MAX];
        strip_deleted_into(requested_path, normalized, sizeof(normalized));
        if (is_system_library_path(normalized) || is_framework_owned_directory(normalized))
            return false;
        return true;
    }

    bool Syscall::query_memory_range(uintptr_t address, size_t length,
                                     MemoryRangeState *state)
    {
        if (state == nullptr || length == 0 || address == 0)
            return false;

        const uintptr_t end = address + length;
        if (end <= address)
            return false; // 溢出

        QueryRangeContext ctx;
        ctx.cursor = address;
        ctx.end = end;

        if (!for_each_maps_entry(visit_query_range_entry, &ctx))
            return false;

        *state = MemoryRangeState{};
        state->fully_mapped = ctx.covered && ctx.cursor >= end;
        state->all_executable = state->fully_mapped && ctx.all_executable;
        state->all_readable = state->fully_mapped && ctx.all_readable;
        return true;
    }

    bool Syscall::collect_exec_maps_ranges(const std::string &file_path,
                                           std::vector<ExecRange> *out)
    {
        if (out == nullptr)
            return false;

        char wanted[PATH_MAX];
        strip_deleted_into(file_path.c_str(), wanted, sizeof(wanted));
        if (wanted[0] == '\0')
            return true;

        CollectMapsRangeContext ctx;
        ctx.wanted = wanted;
        ctx.out = out;
        return for_each_maps_entry(visit_collect_maps_range, &ctx);
    }

    void Syscall::collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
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

        const ElfW(Phdr) *headers = static_cast<const ElfW(Phdr) *>(phdr);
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

    bool Syscall::collect_loaded_library_ranges(const std::string &path,
                                                std::vector<ExecRange> *out)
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

    bool Syscall::is_library_linked(const std::string &path)
    {
        // 轮询路径：不打日志、不解析段。
        return find_library_match(path, nullptr, false);
    }

    bool Syscall::collect_main_executable_ranges(std::string *path,
                                                 std::vector<ExecRange> *out)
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
        {
            ResolvePathContext ctx;
            ctx.address = lookup.bias;
            ctx.out = executable;
            ctx.size = sizeof(executable);
            for_each_maps_entry(visit_containing_entry, &ctx);
        }
        if (executable[0] == '\0')
            read_self_exe(executable, sizeof(executable));

        // 系统进程（app_process / linker64）的 main executable 不属于「直接启动的
        // 应用 ELF」。用 linker64 加载 PROGRAM 时第一项仍是 linker64，只能跳过。
        if (executable[0] == '\0' || is_system_library_path(executable))
            return false;

        collect_exec_elf_ranges(executable, lookup.bias, lookup.phdr, lookup.phnum, out);
        if (path != nullptr)
            *path = executable;
        return true;
    }

    size_t Syscall::read_self_memory(uintptr_t address, void *out, size_t size)
    {
        if (out == nullptr || size == 0 || address == 0)
            return 0;

        struct iovec local;
        struct iovec remote;
        local.iov_base = out;
        local.iov_len = size;
        remote.iov_base = reinterpret_cast<void *>(address);
        remote.iov_len = size;

        // raw syscall：crc 模块 hook 了 libc 的 process_vm_readv 并在 pid == self
        // 时返回自己的数据，走 libc 会读到被替换的字节。
        const long copied = syscall(__NR_process_vm_readv, getpid(),
                                    &local, 1UL, &remote, 1UL, 0UL);
        if (copied <= 0)
            return 0;
        return static_cast<size_t>(copied) > size ? size : static_cast<size_t>(copied);
    }

    size_t Syscall::page_size_bytes()
    {
        static const size_t cached = compute_page_size();
        return cached;
    }

    bool Syscall::is_syscall_instruction(uintptr_t address)
    {
        uint32_t insn = 0;
        return read_self_memory(address, &insn, sizeof(insn)) == sizeof(insn) &&
               insn == 0xD4000001u;
    }

    bool Syscall::prepare_code_page_for_patch(uintptr_t address)
    {
        const size_t page = page_size_bytes();
        const uintptr_t page_base = address & ~(uintptr_t)(page - 1);
        const uintptr_t page_end = page_base + page;
        if (page_end <= page_base)
            return false;

        PageProtectionContext ctx;
        ctx.page_base = page_base;
        ctx.page_end = page_end;
        for_each_maps_entry(visit_prepare_page, &ctx);
        if (!ctx.patchable || ctx.protection == 0)
            return false;

        // 预演 Dobby 的页操作：加得上写权限、还能恢复原权限，才交给它。
        // 用 raw syscall，避免绕回本模块自己的 mprotect hook。
        if (syscall(__NR_mprotect, page_base, page, ctx.protection | PROT_WRITE) != 0)
            return false;
        if (syscall(__NR_mprotect, page_base, page, ctx.protection) != 0)
        {
            // 恢复失败比不装更糟：页面会留在可写可执行状态。
            LOGE("syscall scan: failed to restore protection at %p: errno=%d",
                 reinterpret_cast<void *>(page_base), errno);
            return false;
        }
        return true;
    }

    size_t Syscall::capture_code_pages(uintptr_t address, size_t length,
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
            // 单页权限查询：页完整落在一个映射里才记录。
            PageProtectionContext ctx;
            ctx.page_base = current;
            ctx.page_end = current + page;
            for_each_maps_entry(visit_single_page, &ctx);
            if (ctx.found && ctx.protection != 0)
            {
                out[captured].page = current;
                out[captured].protection = ctx.protection;
                ++captured;
            }
            if (current >= last_page)
                break;
        }
        return captured;
    }

    void Syscall::restore_code_pages(const CodePageProtection *pages, size_t count)
    {
        if (pages == nullptr)
            return;
        const size_t page = page_size_bytes();
        for (size_t i = 0; i < count; ++i)
        {
            // 原本就不可写的页（普通代码段）：Dobby 留下的 r-x 正是原样。
            if ((pages[i].protection & PROT_WRITE) == 0)
                continue;
            if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0)
            {
                LOGE("syscall scan: failed to restore write permission at %p: errno=%d",
                     reinterpret_cast<void *>(pages[i].page), errno);
            }
        }
    }

    void Syscall::restore_code_pages_strict(const CodePageProtection *pages, size_t count)
    {
        if (pages == nullptr)
            return;
        const size_t page = page_size_bytes();
        for (size_t i = 0; i < count; ++i)
        {
            if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0)
            {
                LOGE("syscall scan: failed to restore protection at %p: errno=%d",
                     reinterpret_cast<void *>(pages[i].page), errno);
            }
        }
    }

    int Syscall::scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                                   SyscallSiteVisitor visitor, bool *aborted,
                                   bool require_executable)
    {
        if (aborted != nullptr)
            *aborted = false;
        if (start >= end || visitor == nullptr)
            return 0;

        const char *origin = source != nullptr ? source : "?";

        // fail-closed：证明不了「整段可读（且要求时可执行）」就一个站点都不扫。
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

    int Syscall::scan_exec_ranges(const char *source, const std::vector<ExecRange> &ranges,
                                  SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr)
            return 0;
        return scan_ranges(source, ranges, visitor);
    }

    int Syscall::scan_loaded_library(const char *requested_path,
                                     SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr || !is_worth_scanning(requested_path))
            return 0;

        const char *requested_name = basename_of(requested_path);
        if (requested_name == nullptr || requested_name[0] == '\0')
            return 0;

        // dlopen 的入参可能是相对路径 / 软链接，真实映射路径以 maps 为准。
        std::vector<std::string> candidates;
        CandidateContext ctx;
        ctx.requested_name = requested_name;
        ctx.candidates = &candidates;
        for_each_maps_entry(visit_candidate_entry, &ctx);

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

    int Syscall::scan_main_executable(SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr)
            return 0;

        std::string path;
        std::vector<ExecRange> ranges;
        if (!collect_main_executable_ranges(&path, &ranges))
            return 0;

        return scan_ranges(path.c_str(), ranges, visitor);
    }

    bool Syscall::is_android_java_process()
    {
        JavaProcessContext ctx;
        for_each_maps_entry(visit_java_process_entry, &ctx);
        return ctx.found;
    }

    int Syscall::record_virtual_application_libraries(SyscallSiteVisitor visitor)
    {
        if (visitor == nullptr)
            return 0;

        std::unordered_set<std::string> libraries;
        LibraryCollectContext ctx;
        ctx.libraries = &libraries;
        for_each_maps_entry(visit_library_entry, &ctx);

        int scanned = 0;
        for (const std::string &path : libraries)
        {
            if (!is_library_linked(path))
                continue;
            scanned += scan_loaded_library(path.c_str(), visitor);
        }
        return scanned;
    }
} // namespace box
