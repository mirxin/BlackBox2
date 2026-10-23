#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "loader_watch.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <unordered_set>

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

                // 再确认它属于某个已加载的 so。真实的返回地址一定能被 dladdr 解析，
                // 这样可以挡住“从 trampoline 栈槽里读到的其实是别的地址”这种意外。
                // 这里在 dlopen 入口处调用是安全的：此时 linker 的 lock 还没拿到。
                Dl_info info = {};
                if (dladdr(reinterpret_cast<void *>(caller), &info) == 0 ||
                    info.dli_fbase == nullptr)
                {
                    LOGW("syscall hook: %s(%s): caller %p does not belong to a loaded module; "
                         "the load result cannot be observed",
                         kind, filename,
                         reinterpret_cast<void *>(caller));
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
                }
            }

            void on_dlopen_enter(void *address, DobbyRegisterContext *context)
            {
                (void)address;
                if (context == nullptr || suspended())
                {
                    return;
                }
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
