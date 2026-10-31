#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall_hook.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <dlfcn.h>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <unistd.h>

#include <sys/syscall.h>

#include <dobby.h>

#include "../log.h"
#include "hooks/hooks.h"
#include "syscall_scan.h"

namespace box::syscall_hook
{
    namespace
    {

        // ---------------------------------------------------------------------------
        // svc 消费者位图 / 观察者表
        // ---------------------------------------------------------------------------

        // 安装是全量的，这里才是唯一的决策点：没登记的号一条位图查询就返回。
        std::atomic<uint64_t> g_intercepted_syscalls[kSyscallMaskBits / 64] = {};

        struct SvcObserverEntry
        {
            int syscall_number = -1;
            SvcObserver observer = nullptr;
        };

        // 观察者表很小，注册只发生在初始化阶段：先写内容、再 release 递增计数发布，
        // 读侧只 acquire 加载计数即可无锁遍历。
        SvcObserverEntry g_svc_observers[kMaxSvcObservers];
        std::atomic<int> g_svc_observer_count{0};
        std::mutex g_svc_observer_mutex;

        // ---------------------------------------------------------------------------
        // svc 站点插桩状态
        // ---------------------------------------------------------------------------

        // DobbyInstrument 在站点处改写的字节数上限（分支 + 被搬运的后续指令共 16
        // 字节）。站点所在的这 16 字节必须落在同一个可执行映射里。
        constexpr size_t kInstrumentPatchSize = 16;

        // 诊断开关：只跳过“静态解不出号”的站点（-1）。默认关闭：-1 站点正是应用
        // 内联封装 syscall 时唯一能覆盖到的部分。留着只用于 A/B 定位补丁副作用。
        bool skip_unknown_sites_enabled()
        {
            static const bool enabled = []()
            {
                const char *value = getenv("BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES");
                return value != nullptr && value[0] == '1' && value[1] == '\0';
            }();
            return enabled;
        }

        std::mutex g_hook_mutex;
        std::mutex g_install_mutex;

        std::unordered_map<void *, std::string> g_hooked_sites;

        bool g_hooks_installed = false;
        int g_hooks_count = 0;

        // ---------------------------------------------------------------------------
        // 加载器监听状态
        // ---------------------------------------------------------------------------

        std::atomic<int> g_suspend_depth{0};

        // 加载完成后处理 svc #0 的 visitor（由安装写入，安装完成后只读）。
        std::atomic<SyscallSiteVisitor> g_visitor{nullptr};

        // 入口观察点的安装状态。只在安装锁内修改。
        bool g_dlopen_watched = false;
        bool g_android_dlopen_ext_watched = false;

        // 扫描期间再触发 dlopen 只透传，避免递归。
        thread_local bool g_in_scan = false;

        void on_load_return(void *address, DobbyRegisterContext *context);
        void on_syscall_instruction(void *address, DobbyRegisterContext *context);

        // 宿主正在 fork / 注入暂停窗口时，加载事件与后台扫描都不动作。
        bool suspended()
        {
            return g_suspend_depth.load(std::memory_order_acquire) > 0;
        }

        // ---------------------------------------------------------------------------
        // svc 站点插桩
        // ---------------------------------------------------------------------------

        bool hook_syscall_site(const char *source, int syscall_number, void *site)
        {
            if (site == nullptr)
                return true;

            // 安装阶段不做号过滤：应用常把 syscall 封装成内联汇编或自定义调用约定，
            // 号要么只能运行期从 x8 读（-1），要么虽然可解但当前没人登记。现在漏装
            // 之后也补不回来（扫描按文件去重），所以统一装上，运行期再查位图。
            if (syscall_number < 0 && skip_unknown_sites_enabled())
            {
                LOGD("syscall hook: skip %s at %p (unknown static syscall number, diagnostic mode)",
                     source != nullptr ? source : "?", site);
                return true;
            }

            {
                std::lock_guard<std::mutex> lock(g_hook_mutex);
                if (!g_hooked_sites.emplace(site, source != nullptr ? source : "").second)
                    return true;
            }

            // Dobby 只按首地址所在页改页属性，但会改写 kInstrumentPatchSize 字节。
            // 窗口跨页时可能写到数据页/空洞：只有在跨 4KB 边界时才需要查 maps
            // （站点本身来自已校验的可执行区间，同页必然仍可执行；4KB 的整数倍也
            // 一定是更大页的边界，因此这个判断只多查、不会漏查）。
            const uintptr_t site_address = reinterpret_cast<uintptr_t>(site);
            if ((site_address & (0x1000u - 1)) + kInstrumentPatchSize > 0x1000u)
            {
                MemoryRangeState patch_window;
                if (!query_memory_range(site_address, kInstrumentPatchSize, &patch_window) ||
                    !patch_window.fully_mapped || !patch_window.all_executable)
                {
                    std::lock_guard<std::mutex> lock(g_hook_mutex);
                    g_hooked_sites.erase(site);
                    LOGD("syscall hook: skip %s at %p (patch window crosses an executable mapping)",
                         source != nullptr ? source : "?", site);
                    return true;
                }
            }

            // Dobby 改写目标页表项并共用内部执行内存池，不是线程安全的：加载线程与
            // 后台扫描线程可能同时走到这里，必须串行化。
            int result = RT_FAILED;
            {
                PatchGuard guard;
                result = DobbyInstrument(site, on_syscall_instruction);
            }
            if (result != RT_SUCCESS)
            {
                std::lock_guard<std::mutex> lock(g_hook_mutex);
                g_hooked_sites.erase(site);
                LOGW("syscall hook: unable to instrument %s at %p (syscall #%d)",
                     source != nullptr ? source : "?", site, syscall_number);
            }
            return true;
        }

        void on_syscall_instruction(void *address, DobbyRegisterContext *context)
        {
            if (context == nullptr)
                return;

            const int syscall_number = static_cast<int>(context->general.regs.x8);

            // 快路径：没有任何模块登记过这个号，立刻返回，relay 继续执行原指令。
            if (!is_syscall_intercepted(syscall_number))
                return;

            // 具体 syscall 的语义在 hooks/ 里，这里只负责分派。
            if (syscall_number == static_cast<int>(__NR_mprotect))
                hooks::on_mprotect_syscall(address, context);

            dispatch_svc_observers(syscall_number, address, context);
        }

        // ---------------------------------------------------------------------------
        // 调用者返回地址 / 待处理加载
        // ---------------------------------------------------------------------------

        // DobbyInstrument 的回调在“被 patch 的指令执行之前”触发，此时 x30 仍是调用者
        // 的返回地址，Dobby 的 closure bridge 把它原样存进 DobbyRegisterContext::lr，
        // 所以优先用 lr，不需要解引用调用者栈。
        //
        // 兜底：closure trampoline 用 `sub sp, #16 ; str x30, [sp, #8]` 把返回地址存在
        // 原 SP 下方 8 字节，而 ctx->sp 记录的正是原 SP，因此 [sp - 8] 是同一个值。
        uintptr_t caller_address(const DobbyRegisterContext *context)
        {
            if (context == nullptr)
                return 0;
            if (context->lr != 0)
                return static_cast<uintptr_t>(context->lr);
            if (context->sp < sizeof(uintptr_t) ||
                (context->sp & (sizeof(uintptr_t) - 1)) != 0)
            {
                return 0;
            }
            return *reinterpret_cast<const uintptr_t *>(context->sp - sizeof(uintptr_t));
        }

        // 一次“已进入 dlopen、还没返回”的加载记录。放在 thread_local 数组里，注意
        // 别把单线程 TLS 撑太大（应用数据目录下的 so 路径通常不到 110 字节）。
        constexpr int kMaxPendingLoads = 4;
        constexpr int kPendingPathSize = 512;

        struct PendingLoad
        {
            void *return_site = nullptr;
            char path[kPendingPathSize] = {};
        };

        // dlopen 在哪个线程进入就在哪个线程返回，pending 只需线程内可见。
        thread_local PendingLoad g_pending_loads[kMaxPendingLoads];
        thread_local int g_pending_load_count = 0;

        // 已装过返回点观察的调用点（同一个 `bl dlopen` 只装一次）。
        std::mutex g_return_site_mutex;
        std::unordered_set<void *> g_return_sites;

        void remove_pending_at(int index)
        {
            if (index < 0 || index >= g_pending_load_count)
                return;
            if (index + 1 < g_pending_load_count)
            {
                memmove(&g_pending_loads[index], &g_pending_loads[index + 1],
                        sizeof(PendingLoad) * (g_pending_load_count - index - 1));
            }
            --g_pending_load_count;
        }

        // 在返回点装观察点。true 表示“现在可以观测这次加载的返回值”。
        bool instrument_return_site(void *site)
        {
            if (site == nullptr)
                return false;

            {
                std::lock_guard<std::mutex> lock(g_return_site_mutex);
                if (!g_return_sites.insert(site).second)
                    return true; // 这个调用点已经装过
            }

            int result = RT_FAILED;
            {
                PatchGuard guard;
                result = DobbyInstrument(site, on_load_return);
            }
            if (result != RT_SUCCESS)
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
                return;
            const SyscallSiteVisitor visitor = g_visitor.load(std::memory_order_acquire);
            if (visitor == nullptr)
                return;
            g_in_scan = true;
            scan_loaded_library(filename, visitor);
            g_in_scan = false;
        }

        // 返回点装不上时的兜底队列：先把路径记下来，等下一次加载的入口回调再扫。
        constexpr int kMaxDeferredPaths = 4;

        std::mutex g_deferred_mutex;
        char g_deferred_paths[kMaxDeferredPaths][kPendingPathSize];
        int g_deferred_count = 0;

        void defer_scan(const char *filename)
        {
            if (filename == nullptr || filename[0] == '\0')
                return;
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
                ++g_deferred_count;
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
                    memcpy(paths, g_deferred_paths, sizeof(paths[0]) * count);
            }
            for (int i = 0; i < count; ++i)
                scan_after_load(paths[i]);
        }

        // ---------------------------------------------------------------------------
        // 后台扫描队列
        // ---------------------------------------------------------------------------

        // 匿名可执行调用点（ART JIT code cache、加载器跳板等）不能装返回点：这些页
        // 不是编译器生成的常规函数，DobbyInstrument 会把 next-hop 算到页内别处，
        // 实测直接崩（pc == x17，sp 落在未映射区）。改为把加载路径交给后台线程，
        // 等库真正加载完成后再扫。
        //
        // 就绪判据是“能在 dl_iterate_phdr 里找到这个库”：该调用需要 linker 锁，
        // 加载线程还卡在 dlopen 里时它会阻塞，返回即说明加载已结束。绝不能在 maps
        // 里一出现可执行段就 patch：那是在跟加载器抢同一份代码页（段已 mmap 但
        // 重定位/构造器还没跑完，Dobby 非原子改写会留下撕裂指令，还会破坏自带
        // 完整性校验的 so）。
        constexpr int kScanQueueSize = 8;

        // 轮询参数：2ms × 2500 ≈ 5 秒。超时基本可判定 dlopen 失败或库名匹配不上。
        constexpr int kScanPollIntervalUs = 2000;
        constexpr int kScanPollAttempts = 2500;

        std::mutex g_scan_queue_mutex;
        std::condition_variable g_scan_queue_cv;
        char g_scan_queue[kScanQueueSize][kPendingPathSize];
        int g_scan_queue_count = 0;
        bool g_scan_worker_started = false;

        // 库已加载完成（linker 可见）时扫描；还没就绪返回 -1，调用方稍后重试。
        int scan_library_when_linked(const char *wanted_path)
        {
            if (wanted_path == nullptr || wanted_path[0] == '\0')
                return 0;
            const SyscallSiteVisitor visitor = g_visitor.load(std::memory_order_acquire);
            if (visitor == nullptr)
                return 0;

            if (!is_library_linked(wanted_path))
                return -1;

            // 就绪后复用 scan_loaded_library：它按 maps 找真实路径、做去重、逐段回调。
            return scan_loaded_library(wanted_path, visitor);
        }

        void scan_worker_main()
        {
            for (;;)
            {
                char path[kPendingPathSize] = {};
                {
                    std::unique_lock<std::mutex> lock(g_scan_queue_mutex);
                    // 队列空时挂起而不是每 2ms 醒一次：这个线程活到进程结束，空转在
                    // Doze / 后台进程里是纯耗电。
                    g_scan_queue_cv.wait(lock, [] { return g_scan_queue_count > 0; });
                    memcpy(path, g_scan_queue[0], sizeof(path));
                    if (g_scan_queue_count > 1)
                    {
                        memmove(&g_scan_queue[0], &g_scan_queue[1],
                                sizeof(g_scan_queue[0]) * (g_scan_queue_count - 1));
                    }
                    --g_scan_queue_count;
                }

                int scanned = -1;
                for (int i = 0; i < kScanPollAttempts; ++i)
                {
                    if (suspended())
                    {
                        // 宿主正在 fork / 注入暂停窗口：不碰 linker、不 patch 代码段。
                        usleep(kScanPollIntervalUs);
                        continue;
                    }
                    scanned = scan_library_when_linked(path);
                    if (scanned >= 0)
                        break;
                    usleep(kScanPollIntervalUs);
                }

                if (scanned < 0)
                {
                    LOGW("syscall scan: %s never appeared in dl_iterate_phdr; scan skipped", path);
                }
                else if (scanned == 0)
                {
                    LOGI("syscall scan: %s finished loading, but there was nothing new to scan", path);
                }
                else
                {
                    LOGI("syscall scan: %s finished loading (linker visible); %d library(ies) scanned",
                         path, scanned);
                }
            }
        }

        void enqueue_scan(const char *filename)
        {
            if (filename == nullptr || filename[0] == '\0')
                return;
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
                    ++g_scan_queue_count;
                if (g_scan_worker_started)
                {
                    // 锁还持有：等 worker 重新检查谓词时计数已经加过，不会丢唤醒。
                    g_scan_queue_cv.notify_one();
                    return;
                }
                g_scan_worker_started = true;
            }
            try
            {
                std::thread(scan_worker_main).detach();
            }
            catch (...)
            {
                // 线程创建失败（极少见）：放回标志，下次 dlopen 再试。
                std::lock_guard<std::mutex> lock(g_scan_queue_mutex);
                g_scan_worker_started = false;
                LOGW("syscall scan: unable to start the background scan worker");
            }
        }

        // ---------------------------------------------------------------------------
        // 加载入口
        // ---------------------------------------------------------------------------

        void record_pending_load(const char *kind, const char *filename, uintptr_t caller)
        {
            if (filename == nullptr || filename[0] == '\0')
                return; // dlopen(NULL, ...) 之类，没有新库

            // 只关心应用 so：系统库、注入库、明显不是 so 的加载直接忽略。
            if (!is_worth_scanning(filename))
                return;

            // 只看绝对路径：应用 so 由 android_dlopen_ext 用绝对路径加载；"libc.so"
            // 这类裸名是 linker/框架内部加载，扫它们只会白跑系统库（还可能给 libc
            // 的 syscall() 本身装观察点）。
            if (filename[0] != '/' || caller == 0)
                return;

            // caller 必须真的是一条可执行指令，否则不往那里装补丁。
            MemoryRangeState state;
            if (!query_memory_range(caller, sizeof(uint32_t), &state) ||
                !state.fully_mapped || !state.all_executable)
            {
                LOGW("syscall hook: %s(%s): caller %p is not executable; "
                     "the load result cannot be observed",
                     kind, filename, reinterpret_cast<void *>(caller));
                return;
            }

            // 前 4 次把 caller 所在映射打出来，方便定位“为什么走了后台队列”。
            bool mapped = false;
            char caller_perm[8] = {};
            char caller_path[PATH_MAX] = {};
            for_each_maps_entry([&](const MapsEntry &entry)
                                {
                if (caller < entry.start || caller >= entry.end) return true;
                mapped = true;
                memcpy(caller_perm, entry.perm, sizeof(caller_perm));
                snprintf(caller_path, sizeof(caller_path), "%s", entry.path);
                return false; });
            if (!mapped)
            {
                LOGW("syscall hook: %s(%s): caller %p is not inside any mapping; "
                     "the load result cannot be observed",
                     kind, filename, reinterpret_cast<void *>(caller));
                return;
            }

            static std::atomic<int> caller_logs{0};
            if (caller_logs.fetch_add(1) < 4)
            {
                LOGI("syscall hook: %s(%s): caller %p perm=%s path=%s", kind, filename,
                     reinterpret_cast<void *>(caller), caller_perm,
                     caller_path[0] != '\0' ? caller_path : "<anonymous>");
            }

            // [stack] / [heap] 这类特殊映射即使可执行也不能打补丁，否则等于往栈/堆
            // 数据上写分支指令。
            if (caller_path[0] == '[')
            {
                LOGW("syscall hook: %s(%s): caller %p is inside %s; refusing to patch it",
                     kind, filename, reinterpret_cast<void *>(caller), caller_path);
                return;
            }
            // 匿名可执行页（ART JIT cache 等）：不装返回点，交给后台线程。
            if (caller_path[0] != '/')
            {
                LOGI("syscall hook: %s(%s): deferring the scan to the background worker",
                     kind, filename);
                enqueue_scan(filename);
                return;
            }

            PendingLoad pending;
            const int length = snprintf(pending.path, sizeof(pending.path), "%s", filename);
            if (length < 0 || length >= static_cast<int>(sizeof(pending.path)))
                return; // 路径过长，肯定不是要处理的应用 so
            pending.return_site = reinterpret_cast<void *>(caller);

            if (g_pending_load_count >= kMaxPendingLoads)
            {
                // 记录满了：丢掉最旧的一条（通常是失败/异常返回留下的残留）。
                remove_pending_at(0);
            }

            g_pending_loads[g_pending_load_count++] = pending;

            if (!instrument_return_site(pending.return_site))
            {
                // 装不上返回点，这条记录永远不会被消费，立即回收避免槽位泄漏。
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
                return;
            drain_deferred();
            record_pending_load("dlopen",
                                reinterpret_cast<const char *>(context->general.regs.x0),
                                caller_address(context));
        }

        void on_android_dlopen_ext_enter(void *address, DobbyRegisterContext *context)
        {
            (void)address;
            if (context == nullptr || suspended())
                return;
            drain_deferred();
            record_pending_load("android_dlopen_ext",
                                reinterpret_cast<const char *>(context->general.regs.x0),
                                caller_address(context));
        }

        void on_load_return(void *address, DobbyRegisterContext *context)
        {
            if (context == nullptr || suspended())
                return;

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
                return; // 这条指令不是我们关心的 dlopen 返回

            char path[kPendingPathSize] = {};
            memcpy(path, g_pending_loads[index].path, sizeof(path));
            remove_pending_at(index);

            // 返回点是调用方 `bl dlopen` 之后那条指令，此刻 x0 就是 dlopen 的返回值。
            if (reinterpret_cast<void *>(context->general.regs.x0) == nullptr)
            {
                LOGD("syscall hook: %s failed to load", path);
                return;
            }

            scan_after_load(path);
        }

        // ---------------------------------------------------------------------------
        // 加载入口安装
        // ---------------------------------------------------------------------------

        void *resolve_symbol(const char *symbol)
        {
            if (symbol == nullptr)
                return nullptr;
            void *target = dlsym(RTLD_DEFAULT, symbol);
            if (target == nullptr)
                LOGW("syscall hook: unable to resolve %s: %s", symbol, dlerror());
            return target;
        }

        bool instrument_entry(void *target, const char *symbol,
                              dobby_instrument_callback_t handler,
                              std::unordered_set<void *> &used_targets)
        {
            if (target == nullptr || symbol == nullptr || handler == nullptr)
                return false;

            if (!used_targets.emplace(target).second)
            {
                LOGW("syscall hook: skip %s: %p already patched", symbol, target);
                return false;
            }

            int result = RT_FAILED;
            {
                PatchGuard guard;
                result = DobbyInstrument(target, handler);
            }
            if (result != RT_SUCCESS)
            {
                used_targets.erase(target);
                LOGW("syscall hook: unable to instrument %s at %p", symbol, target);
                return false;
            }

            LOGI("syscall hook: instrumented %s at %p", symbol, target);
            return true;
        }

        int install_loader_watch()
        {
            std::unordered_set<void *> used_targets;

            // 幂等：已经装上的入口不再重复 patch（Dobby 会拒绝，日志也容易误导）。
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

        class SuspendGuard
        {
        public:
            SuspendGuard() { g_suspend_depth.fetch_add(1, std::memory_order_acq_rel); }
            ~SuspendGuard()
            {
                int depth = g_suspend_depth.load(std::memory_order_acquire);
                while (depth > 0 &&
                       !g_suspend_depth.compare_exchange_weak(
                           depth, depth - 1, std::memory_order_acq_rel,
                           std::memory_order_acquire))
                {
                }
            }

            SuspendGuard(const SuspendGuard &) = delete;
            SuspendGuard &operator=(const SuspendGuard &) = delete;
        };

    } // namespace

    // ---------------------------------------------------------------------------
    // 消费者位图 / 观察者
    // ---------------------------------------------------------------------------

    void mark_syscall_intercepted(int syscall_number)
    {
        if (syscall_number < 0 || syscall_number >= kSyscallMaskBits)
            return;
        const uint64_t bit = uint64_t(1) << (syscall_number % 64);
        g_intercepted_syscalls[syscall_number / 64].fetch_or(bit, std::memory_order_release);
    }

    bool is_syscall_intercepted(int syscall_number)
    {
        if (syscall_number < 0 || syscall_number >= kSyscallMaskBits)
            return false;
        const uint64_t bit = uint64_t(1) << (syscall_number % 64);
        return (g_intercepted_syscalls[syscall_number / 64].load(std::memory_order_acquire) &
                bit) != 0;
    }

    bool register_svc_observer(int syscall_number, SvcObserver observer)
    {
        if (observer == nullptr || syscall_number < 0)
            return false;

        std::lock_guard<std::mutex> lock(g_svc_observer_mutex);
        const int count = g_svc_observer_count.load(std::memory_order_relaxed);
        for (int i = 0; i < count; ++i)
        {
            if (g_svc_observers[i].syscall_number == syscall_number &&
                g_svc_observers[i].observer == observer)
            {
                // 幂等注册也要保证位图已收录（首次可能因表满而失败过）。
                mark_syscall_intercepted(syscall_number);
                return true;
            }
        }
        if (count >= kMaxSvcObservers)
        {
            LOGW("syscall hook: svc observer table full (%d), syscall #%d not registered",
                 kMaxSvcObservers, syscall_number);
            return false;
        }

        g_svc_observers[count].syscall_number = syscall_number;
        g_svc_observers[count].observer = observer;
        // release：读侧先 acquire 计数，计数可见时表项一定已写完。
        g_svc_observer_count.store(count + 1, std::memory_order_release);

        // 登记消费者位：已装过的 svc 站点命中这个号时才会真正走到 dispatch。
        mark_syscall_intercepted(syscall_number);

        LOGI("syscall hook: svc observer #%d registered for syscall #%d", count + 1,
             syscall_number);
        return true;
    }

    void dispatch_svc_observers(int syscall_number, void *site, DobbyRegisterContext *context)
    {
        const int count = g_svc_observer_count.load(std::memory_order_acquire);
        for (int i = 0; i < count; ++i)
        {
            const SvcObserverEntry &entry = g_svc_observers[i];
            if (entry.syscall_number != syscall_number || entry.observer == nullptr)
                continue;
            entry.observer(site, context);
        }
    }

    // ---------------------------------------------------------------------------
    // 安装 / 入口
    // ---------------------------------------------------------------------------

    int install_raw_syscall_hook()
    {
        std::lock_guard<std::mutex> lock(g_install_mutex);

        // 登记 mprotect 位、登记其按需安装入口、按需装 libc hook、装 open 打印 ——
        // 具体语义都在 syscall/hooks/ 里，这里只调用装配点（幂等）。
        hooks::install_hooks();

        if (g_hooks_installed)
        {
            LOGI("syscall hook: hooks already installed (%d)", g_hooks_count);
            return g_hooks_count;
        }

        int installed = 0;
        {
            // 安装期间 Dobby 自己会改页属性、写代码，先挂起加载事件处理。
            SuspendGuard suspend_guard;
            // 加载入口只装观察点，不改写 dlopen 本身：bionic 的 caller_addr 不受影响。
            installed = install_loader_watch();
            g_hooks_installed = installed > 0;
        }
        g_hooks_count = installed;

        // 只有加载入口装上了才算“可用”：mprotect 装失败不影响应用 so 扫描，
        // 而加载入口装失败时（例如被别的框架先 patch 了）允许下次再试。
        LOGI("syscall hook: installed %d hook(s) (loader entry=%d mprotect=%s)", installed,
             g_hooks_installed ? 1 : 0,
             hooks::mprotect_hook_installed() ? "1" : "deferred");

        if (skip_unknown_sites_enabled())
        {
            LOGW("syscall hook: BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1: svc sites whose number "
                 "cannot be decoded statically are NOT instrumented (diagnostic mode)");
        }

        return installed;
    }

    void preload_init()
    {
        load_all_executive_mem_syscall_hook_from_env();

        install_raw_syscall_hook();

        if (is_android_java_process())
        {
            LOGI("syscall hook: current process is a Virtual Android Application; "
                 "application SO scanning is recorded but not implemented");
            record_virtual_application_libraries();
            return;
        }

        LOGI("syscall hook: current process is a directly started ELF; scanning main executable");
        const int found = scan_main_executable(hook_syscall_site);
        LOGI("syscall hook: main executable scan finished: %d syscall instruction(s)", found);
    }

} // namespace box::syscall_hook
