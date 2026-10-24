#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "loader_watch.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <dlfcn.h>
#include <mutex>
#include <thread>
#include <unordered_set>
#include <unistd.h>

#include <dobby.h>

#include "../log.h"
#include "maps_util.h"
#include "syscall_scan.h"

namespace box::syscall_hook
{
    namespace loader_watch
    {
        namespace
        {

            std::atomic<int> g_suspend_depth{0};

            // 加载完成后处理 svc #0 的 visitor（由 install() 写入，安装完成后只读）。
            std::atomic<SyscallSiteVisitor> g_visitor{nullptr};

            // 入口观察点的安装状态。只由 install() 在 syscall_hook 的安装锁内修改。
            bool g_dlopen_watched = false;
            bool g_android_dlopen_ext_watched = false;

            // 扫描期间再触发 dlopen 只透传，避免递归。
            thread_local bool g_in_scan = false;

            // ---------------------------------------------------------------------------
            // 调用者返回地址
            // ---------------------------------------------------------------------------

            // DobbyInstrument 的回调在“被 patch 的那条指令执行之前”触发，此时 x30 仍是
            // 调用者的返回地址；Dobby 的 closure bridge 会把它原样保存进
            // DobbyRegisterContext::lr。因此这里优先用 lr，不需要再解引用调用者的栈。
            //
            // 兜底：closure trampoline 用 `sub sp, #16 ; str x30, [sp, #8]` 把返回地址存在
            // 原 SP 下方 8 字节，而 DobbyRegisterContext::sp 记录的正是原 SP，所以
            // [ctx->sp - 8] 与 lr 是同一个值。
            uintptr_t caller_address(const DobbyRegisterContext *context)
            {
                if (context == nullptr)
                {
                    return 0;
                }
                if (context->lr != 0)
                {
                    return static_cast<uintptr_t>(context->lr);
                }
                if (context->sp < sizeof(uintptr_t) ||
                    (context->sp & (sizeof(uintptr_t) - 1)) != 0)
                {
                    return 0;
                }
                return *reinterpret_cast<const uintptr_t *>(context->sp - sizeof(uintptr_t));
            }

            // ---------------------------------------------------------------------------
            // 待处理的加载记录
            // ---------------------------------------------------------------------------

            // 一次“已进入 dlopen、还没返回”的加载记录。
            //
            // 记录放在 thread_local 数组里，注意别把单个线程的 TLS 撑得太大
            // （应用数据目录下的 so 路径通常不到 110 字节，512 足够）。
            constexpr int kMaxPendingLoads = 4;
            constexpr int kPendingPathSize = 512;

            struct PendingLoad
            {
                void *return_site = nullptr;
                char path[kPendingPathSize] = {};
            };

            // dlopen 在哪个线程进入就在哪个线程返回，所以 pending 只需要线程内可见。
            thread_local PendingLoad g_pending_loads[kMaxPendingLoads];
            thread_local int g_pending_load_count = 0;

            // 已经装过返回点观察的调用点（同一个 `bl dlopen` 只装一次）。
            std::mutex g_return_site_mutex;
            std::unordered_set<void *> g_return_sites;

            void on_load_return(void *address, DobbyRegisterContext *context);

            void remove_pending_at(int index)
            {
                if (index < 0 || index >= g_pending_load_count)
                {
                    return;
                }
                if (index + 1 < g_pending_load_count)
                {
                    memmove(&g_pending_loads[index], &g_pending_loads[index + 1],
                            sizeof(PendingLoad) * (g_pending_load_count - index - 1));
                }
                --g_pending_load_count;
            }

            // 在返回点装观察点。返回 true 表示“现在可以观测这次加载的返回值”。
            bool instrument_return_site(void *site)
            {
                if (site == nullptr)
                {
                    return false;
                }

                {
                    std::lock_guard<std::mutex> lock(g_return_site_mutex);
                    if (!g_return_sites.insert(site).second)
                    {
                        return true; // 这个调用点已经装过
                    }
                }

                if (DobbyInstrument(site, on_load_return) != RT_SUCCESS)
                {
                    std::lock_guard<std::mutex> lock(g_return_site_mutex);
                    g_return_sites.erase(site);
                    LOGW("syscall hook: unable to instrument loader return site %p", site);
                    return false;
                }

                LOGD("syscall hook: instrumented loader return site %p", site);
                return true;
            }

            void scan_after_load(const char *filename)
            {
                if (filename == nullptr || filename[0] == '\0' || g_in_scan)
                {
                    return;
                }
                const SyscallSiteVisitor visitor = g_visitor.load(std::memory_order_acquire);
                if (visitor == nullptr)
                {
                    return;
                }
                g_in_scan = true;
                scan_loaded_library(filename, visitor);
                g_in_scan = false;
            }

            // 直接从 /proc/self/maps 里已有的可执行映射扫描，绕开 dl_iterate_phdr。
            //
            // scan_loaded_library() 内部会调 dl_iterate_phdr()，而它需要 linker 的锁：
            // 加载线程还卡在 dlopen 里时，后台线程会被这把锁挡上几十毫秒，扫描往往
            // 晚于应用自己的校验（实测 libvat_native.so 从“发现映射”到“开始扫描”
            // 差了 90ms）。这里只读 maps + 直接解码内存，不碰 linker，所以目标 so 的
            // 可执行段一出现就能立刻把 svc #0 instrument 好。
            int scan_mapped_library_fast(const char *wanted_path)
            {
                if (wanted_path == nullptr || wanted_path[0] == '\0' || g_in_scan)
                {
                    return 0;
                }
                const SyscallSiteVisitor visitor = g_visitor.load(std::memory_order_acquire);
                if (visitor == nullptr)
                {
                    return 0;
                }

                const std::string wanted = strip_deleted_suffix(wanted_path);
                if (wanted.empty())
                {
                    return 0;
                }
                const char *wanted_name = basename_of(wanted.c_str());

                int sites = 0;
                g_in_scan = true;
                for_each_maps_entry([&](const MapsEntry &entry)
                                    {
                    if (!is_app_so_path(entry.path) || strchr(entry.perm, 'x') == nullptr ||
                        strchr(entry.perm, 'r') == nullptr) {
                        return true;
                    }
                    const std::string mapped = strip_deleted_suffix(entry.path);
                    if (mapped != wanted &&
                        (wanted_name == nullptr ||
                         strcmp(basename_of(mapped.c_str()), wanted_name) != 0)) {
                        return true;
                    }
                    bool aborted = false;
                    sites += scan_memory_range("loader-fast", entry.start, entry.end,
                                               visitor, &aborted);
                    return !aborted; });
                g_in_scan = false;
                return sites;
            }

            // 返回点装不上时的兜底队列。
            //
            // 正常情况下“加载函数返回、调用方还没恢复执行”的那个指令就是最佳扫描
            // 时机（此时 so 已经完整映射、应用代码还没跑）。但返回点也可能装不上
            // （例如所在页不可写、DobbyInstrument 失败）。这时先把路径记下来，
            // 等下一次加载的入口回调再把它们扫掉——那时它们早就加载完成了。
            constexpr int kMaxDeferredPaths = 4;

            std::mutex g_deferred_mutex;
            char g_deferred_paths[kMaxDeferredPaths][kPendingPathSize];
            int g_deferred_count = 0;

            void defer_scan(const char *filename)
            {
                if (filename == nullptr || filename[0] == '\0')
                {
                    return;
                }
                std::lock_guard<std::mutex> lock(g_deferred_mutex);
                if (g_deferred_count >= kMaxDeferredPaths)
                {
                    memmove(&g_deferred_paths[0], &g_deferred_paths[1],
                            sizeof(g_deferred_paths[0]) * (kMaxDeferredPaths - 1));
                    --g_deferred_count;
                }
                const int length = snprintf(g_deferred_paths[g_deferred_count],
                                            sizeof(g_deferred_paths[0]), "%s", filename);
                if (length > 0 && length < static_cast<int>(sizeof(g_deferred_paths[0])))
                {
                    ++g_deferred_count;
                }
            }

            void drain_deferred()
            {
                char paths[kMaxDeferredPaths][kPendingPathSize] = {};
                int count = 0;
                {
                    std::lock_guard<std::mutex> lock(g_deferred_mutex);
                    count = g_deferred_count;
                    g_deferred_count = 0;
                    if (count > 0)
                    {
                        memcpy(paths, g_deferred_paths, sizeof(paths[0]) * count);
                    }
                }
                for (int i = 0; i < count; ++i)
                {
                    scan_after_load(paths[i]);
                }
            }

            // 匿名可执行调用点（ART 的 JIT code cache、加载器跳板等）不能装返回点：
            // 这些页不是编译器生成的常规函数，DobbyInstrument 会把 next-hop 算到页内
            // 别处，实测直接把进程带崩（pc == x17，sp 落在未映射区）。
            //
            // 改为把“加载路径”放进队列，由一个后台线程盯着 /proc/self/maps：目标 so 的
            // 可执行段一出现就扫描。映射发生在 dlopen 内部（早于重定位、早于
            // JNI_OnLoad），所以通常能在加载返回前把 svc #0 全部 instrument 好。
            constexpr int kScanQueueSize = 8;

            std::mutex g_scan_queue_mutex;
            char g_scan_queue[kScanQueueSize][kPendingPathSize];
            int g_scan_queue_count = 0;
            bool g_scan_worker_started = false;

            bool module_exec_mapped(const char *path)
            {
                if (path == nullptr || path[0] == '\0')
                {
                    return false;
                }
                const char *wanted = basename_of(path);
                bool found = false;
                for_each_maps_entry([&](const MapsEntry &entry) {
                    if (entry.path[0] != '/' || strchr(entry.perm, 'x') == nullptr)
                    {
                        return true;
                    }
                    if (strcmp(entry.path, path) == 0 ||
                        strcmp(basename_of(entry.path), wanted) == 0)
                    {
                        found = true;
                        return false;
                    }
                    return true;
                });
                return found;
            }

            void scan_worker_main()
            {
                for (;;)
                {
                    char path[kPendingPathSize] = {};
                    {
                        std::unique_lock<std::mutex> lock(g_scan_queue_mutex);
                        if (g_scan_queue_count == 0)
                        {
                            lock.unlock();
                            usleep(2000);
                            continue;
                        }
                        memcpy(path, g_scan_queue[0], sizeof(path));
                        if (g_scan_queue_count > 1)
                        {
                            memmove(&g_scan_queue[0], &g_scan_queue[1],
                                    sizeof(g_scan_queue[0]) * (g_scan_queue_count - 1));
                        }
                        --g_scan_queue_count;
                    }

                    bool mapped = false;
                    for (int i = 0; i < 5000; ++i)
                    {
                        if (module_exec_mapped(path))
                        {
                            mapped = true;
                            break;
                        }
                        usleep(200);
                    }
                    if (mapped)
                    {
                        LOGI("syscall scan: %s is mapped, scanning it now", path);
                        const int sites = scan_mapped_library_fast(path);
                        LOGI("syscall scan: %s -> %d svc site(s) instrumented", path, sites);
                    }
                    else
                    {
                        LOGW("syscall scan: %s never appeared in /proc/self/maps", path);
                    }
                }
            }

            void enqueue_scan(const char *filename)
            {
                if (filename == nullptr || filename[0] == '\0')
                {
                    return;
                }
                {
                    std::lock_guard<std::mutex> lock(g_scan_queue_mutex);
                    if (g_scan_queue_count >= kScanQueueSize)
                    {
                        // 满了说明一直在加载：丢掉最旧的一条，新的更可能是我们要的。
                        memmove(&g_scan_queue[0], &g_scan_queue[1],
                                sizeof(g_scan_queue[0]) * (kScanQueueSize - 1));
                        --g_scan_queue_count;
                    }
                    const int length = snprintf(g_scan_queue[g_scan_queue_count],
                                                sizeof(g_scan_queue[0]), "%s", filename);
                    if (length > 0 && length < static_cast<int>(sizeof(g_scan_queue[0])))
                    {
                        ++g_scan_queue_count;
                    }
                    if (g_scan_worker_started)
                    {
                        return;
                    }
                    g_scan_worker_started = true;
                }
                std::thread(scan_worker_main).detach();
            }

            void record_pending_load(const char *kind, const char *filename, uintptr_t caller)
            {
                if (filename == nullptr || filename[0] == '\0')
                {
                    return; // dlopen(NULL, ...) 之类，没有新库
                }

                // 只关心应用 so：系统库、注入库、明显不是 so 的加载直接忽略，
                // 省掉返回点观察。
                if (!is_worth_scanning(filename))
                {
                    return;
                }

                // 只看绝对路径：应用 so 由 android_dlopen_ext 用绝对路径加载；
                // "libc.so" / "libstatssocket.so" 这类裸名字是 linker/框架内部的
                // 加载，扫它们只会白跑一遍系统库的可执行段（还可能给 libc 的
                // syscall() 本身装观察点）。
                if (filename[0] != '/')
                {
                    return;
                }

                if (caller == 0)
                {
                    return;
                }

                // caller 必须真的是一条可执行指令，否则不往那里装补丁。
                MemoryRangeState state;
                if (!query_memory_range(caller, sizeof(uint32_t), &state) ||
                    !state.fully_mapped || !state.all_executable)
                {
                    LOGW("syscall hook: %s(%s): caller %p is not executable; "
                         "the load result cannot be observed",
                         kind, filename,
                         reinterpret_cast<void *>(caller));
                    return;
                }

                // 这里只要求 caller 是一条真实可执行指令（上面的 query_memory_range
                // 已经校验过 fully_mapped + all_executable）。返回点补丁会在
                // “加载函数刚返回、调用方还没恢复执行”时触发，正好是扫描的时机。
                //
                // 但实测 libnativeloader/libart 里的调用点经常落在匿名可执行映射里
                // （ART 的 JIT code cache、注入器的跳板页等）。这类页不是编译器生成的
                // 常规函数，DobbyInstrument 会把 next-hop 算到页内别处，一执行就崩
                // （pc == x17，sp 落在未映射区）。因此下面的规则是：
                //   - 名字以 '/' 开头的模块内调用点 -> 照旧在返回点装补丁；
                //   - 匿名页 / 其它特殊映射 -> 不装补丁，把路径交给后台扫描线程。
                // 为了还能定位问题，前几次把 caller 所在的映射打出来。
                bool mapped = false;
                char caller_perm[8] = {};
                char caller_path[PATH_MAX] = {};
                for_each_maps_entry([&](const MapsEntry &entry) {
                    if (caller < entry.start || caller >= entry.end) {
                        return true;
                    }
                    mapped = true;
                    memcpy(caller_perm, entry.perm, sizeof(caller_perm));
                    const int length = snprintf(caller_path, sizeof(caller_path), "%s", entry.path);
                    if (length < 0 || length >= static_cast<int>(sizeof(caller_path))) {
                        caller_path[sizeof(caller_path) - 1] = '\0';
                    }
                    return false;
                });
                if (!mapped)
                {
                    LOGW("syscall hook: %s(%s): caller %p is not inside any mapping; "
                         "the load result cannot be observed",
                         kind, filename,
                         reinterpret_cast<void *>(caller));
                    return;
                }

                static std::atomic<int> caller_logs{0};
                if (caller_logs.fetch_add(1) < 4)
                {
                    LOGI("syscall hook: %s(%s): caller %p perm=%s path=%s",
                         kind, filename,
                         reinterpret_cast<void *>(caller),
                         caller_perm,
                         caller_path[0] != '\0' ? caller_path : "<anonymous>");
                }
                if (caller_path[0] == '[')
                {
                    // [stack] / [heap] 这类特殊映射即使可执行也不能打补丁，
                    // 否则等于往栈/堆数据上写分支指令。
                    LOGW("syscall hook: %s(%s): caller %p is inside %s; refusing to patch it",
                         kind, filename,
                         reinterpret_cast<void *>(caller), caller_path);
                    return;
                }
                if (caller_path[0] != '/')
                {
                    // 匿名可执行页：不装返回点（会崩，见上面 scan_worker_main 的注释），
                    // 交给后台线程在 so 映射完成后扫描。
                    LOGI("syscall hook: %s(%s): deferring the scan to the background worker", kind, filename);
                    enqueue_scan(filename);
                    return;
                }

                PendingLoad pending;
                const int length = snprintf(pending.path, sizeof(pending.path), "%s", filename);
                if (length < 0 || length >= static_cast<int>(sizeof(pending.path)))
                {
                    return; // 路径过长，肯定不是我们要处理的应用 so
                }
                pending.return_site = reinterpret_cast<void *>(caller);

                if (g_pending_load_count >= kMaxPendingLoads)
                {
                    // 记录满了：丢掉最旧的一条（通常是失败/异常返回留下的残留）。
                    remove_pending_at(0);
                }

                g_pending_loads[g_pending_load_count++] = pending;

                if (!instrument_return_site(pending.return_site))
                {
                    // 装不上返回点观察，这条记录永远不会被消费，立即回收，避免槽位泄漏。
                    remove_pending_at(g_pending_load_count - 1);
                    LOGW("syscall hook: %s(%s): the load result will not be scanned this time",
                         kind, filename);
                    defer_scan(filename);
                }
            }

            void on_dlopen_enter(void *address, DobbyRegisterContext *context)
            {
                (void)address;
                if (context == nullptr || suspended())
                {
                    return;
                }
                drain_deferred();
                record_pending_load("dlopen", reinterpret_cast<const char *>(context->general.regs.x0),
                                    caller_address(context));
            }

            void on_android_dlopen_ext_enter(void *address, DobbyRegisterContext *context)
            {
                (void)address;
                if (context == nullptr || suspended())
                {
                    return;
                }
                drain_deferred();
                record_pending_load("android_dlopen_ext",
                                    reinterpret_cast<const char *>(context->general.regs.x0),
                                    caller_address(context));
            }

            void on_load_return(void *address, DobbyRegisterContext *context)
            {
                if (context == nullptr || suspended())
                {
                    return;
                }

                // 取出这个返回点对应的记录（嵌套 dlopen 时取最新的一条）。
                int index = -1;
                for (int i = g_pending_load_count - 1; i >= 0; --i)
                {
                    if (g_pending_loads[i].return_site == address)
                    {
                        index = i;
                        break;
                    }
                }
                if (index < 0)
                {
                    return; // 这条指令不是我们关心的 dlopen 返回
                }

                char path[kPendingPathSize] = {};
                memcpy(path, g_pending_loads[index].path, sizeof(path));
                remove_pending_at(index);

                // 返回点是调用方 `bl dlopen` 之后那条指令，此刻 x0 就是 dlopen 的返回值。
                void *handle = reinterpret_cast<void *>(context->general.regs.x0);
                if (handle == nullptr)
                {
                    LOGD("syscall hook: %s failed to load", path);
                    return;
                }

                scan_after_load(path);
            }

            // ---------------------------------------------------------------------------
            // 安装
            // ---------------------------------------------------------------------------

            void *resolve_symbol(const char *symbol)
            {
                if (symbol == nullptr)
                {
                    return nullptr;
                }
                void *target = dlsym(RTLD_DEFAULT, symbol);
                if (target == nullptr)
                {
                    LOGW("syscall hook: unable to resolve %s: %s", symbol, dlerror());
                }
                return target;
            }

            bool instrument_entry(void *target, const char *symbol,
                                  dobby_instrument_callback_t handler,
                                  std::unordered_set<void *> &used_targets)
            {
                if (target == nullptr || symbol == nullptr || handler == nullptr)
                {
                    return false;
                }

                if (!used_targets.emplace(target).second)
                {
                    LOGW("syscall hook: skip %s: %p already patched", symbol, target);
                    return false;
                }

                if (DobbyInstrument(target, handler) != RT_SUCCESS)
                {
                    used_targets.erase(target);
                    LOGW("syscall hook: unable to instrument %s at %p", symbol, target);
                    return false;
                }

                LOGI("syscall hook: instrumented %s at %p", symbol, target);
                return true;
            }

        } // namespace

        int install(SyscallSiteVisitor visitor)
        {
            g_visitor.store(visitor, std::memory_order_release);

            std::unordered_set<void *> used_targets;

            // 幂等：已经装上的入口不再重复 patch（Dobby 会拒绝，且日志容易误导）。
            if (!g_dlopen_watched)
            {
                g_dlopen_watched = instrument_entry(resolve_symbol("dlopen"), "dlopen",
                                                    on_dlopen_enter, used_targets);
            }

            if (!g_android_dlopen_ext_watched)
            {
                g_android_dlopen_ext_watched = instrument_entry(
                    resolve_symbol("android_dlopen_ext"), "android_dlopen_ext",
                    on_android_dlopen_ext_enter, used_targets);
            }

            const int installed = (g_dlopen_watched ? 1 : 0) +
                                  (g_android_dlopen_ext_watched ? 1 : 0);

            if (installed == 0)
            {
                LOGE("syscall hook: no loader entry was instrumented; "
                     "application so files loaded through dlopen will not be scanned");
            }

            return installed;
        }

        void suspend()
        {
            g_suspend_depth.fetch_add(1, std::memory_order_acq_rel);
        }

        void resume()
        {
            int depth = g_suspend_depth.load(std::memory_order_acquire);
            while (depth > 0)
            {
                if (g_suspend_depth.compare_exchange_weak(
                        depth, depth - 1, std::memory_order_acq_rel,
                        std::memory_order_acquire))
                {
                    return;
                }
            }
        }

        bool suspended()
        {
            return g_suspend_depth.load(std::memory_order_acquire) > 0;
        }

    } // namespace loader_watch
} // namespace box::syscall
