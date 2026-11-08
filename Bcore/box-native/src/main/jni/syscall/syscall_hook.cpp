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
#include <unordered_set>
#include <unistd.h>

#include <sys/syscall.h>

#include <dobby.h>

#include "../log.h"
#include "hooks/hooks.h"
#include "syscall_scan.h"
#include "BinarySyscallFinder.h" // 新增：复用短函数判定

namespace box::syscall_hook
{
    namespace
    {

        // ---------------------------------------------------------------------------
        // svc 消费者位图 / 观察者表
        // ---------------------------------------------------------------------------

        // 消费者位图：“哪些 syscall 号有模块关心”。hook_syscall_site 只给位图里
        // 有的号装站点，运行期分派也先查这一位。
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
        // 新库加载完成观察者
        // ---------------------------------------------------------------------------

        // 与 svc 观察者同样的发布方式：先写表项、再 release 递增计数。
        LibraryLoadObserver g_library_load_observers[kMaxLibraryLoadObservers] = {};
        std::atomic<int> g_library_load_observer_count{0};
        std::mutex g_library_load_observer_mutex;

        // 同步分派。调用点是 dlopen 的返回观察点，跑在调用方线程上，此时 linker
        // 已经把这个 so 完整发布（dl_iterate_phdr 可见、maps 里段也齐了），而调用方
        // 才刚拿到句柄、还没用它。注意 Android 的 linker 在 dlopen 内部就跑完了
        // DT_INIT / DT_INIT_ARRAY，所以 so 的 constructor 已经执行过；这里挡住的是
        // 「调用方拿到句柄之后的第一件事」，对 JNI 库就是后面那次 Java → native 调用。
        void dispatch_library_load_observers(const char *path)
        {
            if (path == nullptr || path[0] == '\0')
                return;
            const int count = g_library_load_observer_count.load(std::memory_order_acquire);
            for (int i = 0; i < count; ++i)
            {
                const LibraryLoadObserver observer = g_library_load_observers[i];
                if (observer != nullptr)
                    observer(path);
            }
        }

        // ---------------------------------------------------------------------------
        // svc 站点插桩状态
        // ---------------------------------------------------------------------------

        // DobbyInstrument 在站点处改写的字节数上限（分支 + 被搬运的后续指令共 16
        // 字节）。站点所在的这 16 字节必须落在同一个可执行映射里。
        constexpr size_t kInstrumentPatchSize = 16;

        // 16 字节最多跨两页（站点距页尾不足 16 字节时），留 2 个名额。
        constexpr size_t kMaxPatchedPages = 2;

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

        // 诊断开关：恢复“全量插桩”老行为（每个 svc 站点都装，不管有没有消费者）。
        //
        // 默认关闭，也就是只插桩“有消费者登记”的号（见 hook_syscall_site）。这不是
        // 性能优化，而是正确性问题：DobbyInstrument 会在站点处改写指令字节，而很多
        // 应用 SO 自带完整性校验或按字节特征（AOB/signature scan）定位函数。把
        // libil2cpp.so 里所有 svc #0 都改成跳板之后，这些扫描会直接找不到特征——实测
        // 表现就是 Mod 的 "AOB expected 1 match, found 0"，随后它的后续 patch 打在
        // 错位置，几秒后 SIGSEGV。
        bool instrument_all_sites_enabled()
        {
            static const bool enabled = []()
            {
                const char *value = getenv("BOX_VM_SYSCALL_INSTRUMENT_ALL");
                return value != nullptr && value[0] == '1' && value[1] == '\0';
            }();
            return enabled;
        }

        // 是否登记过任何消费者。为 false 时整条扫描 / 插桩链路都可以直接跳过：
        // 装了也没有回调会跑，却要改写应用 SO 的代码字节（见 hook_syscall_site）。
        bool any_intercepted_syscall()
        {
            if (instrument_all_sites_enabled())
                return true;
            for (int i = 0; i < kSyscallMaskBits / 64; ++i)
            {
                if (g_intercepted_syscalls[i].load(std::memory_order_acquire) != 0)
                    return true;
            }
            return false;
        }

        std::mutex g_hook_mutex;
        std::mutex g_install_mutex;

        // 所有 DobbyInstrument 目标共用一份登记表：Dobby 内部按目标地址建表，同一
        // 地址装两次会破坏它搬运指令的状态。svc 站点、loader 返回点、dlopen 入口
        // 三条安装路径都走 instrument_with_checks，所以只需这一份。
        std::unordered_set<void *> g_instrumented;

        bool g_hooks_installed = false;
        int g_hooks_count = 0;

        // 同一页上的多个站点共用一次“能否加写权限”的预演结果。缓存只在一次扫描期间
        // 有效（进入扫描时清空）；每个站点安装前还会再安全读一次首指令，所以中途
        // dlclose 掉页最多是漏装，不会写坏。
        constexpr int kPatchPageCacheSize = 16;
        thread_local uintptr_t g_patch_page_cache[kPatchPageCacheSize] = {};
        thread_local bool g_patch_page_cache_ok[kPatchPageCacheSize] = {};
        thread_local int g_patch_page_cache_count = 0;

        void reset_patch_page_cache()
        {
            g_patch_page_cache_count = 0;
        }

        void release_instrument_target(void *target)
        {
            std::lock_guard<std::mutex> lock(g_hook_mutex);
            g_instrumented.erase(target);
        }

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

        bool page_patchable_cached(uintptr_t address)
        {
            const uintptr_t page = address & ~(static_cast<uintptr_t>(page_size_bytes()) - 1u);
            for (int i = 0; i < g_patch_page_cache_count; ++i)
            {
                if (g_patch_page_cache[i] == page)
                    return g_patch_page_cache_ok[i]; // 失败也缓存：同一页不必反复预演
            }
            const bool ok = prepare_code_page_for_patch(address);
            if (g_patch_page_cache_count < kPatchPageCacheSize)
            {
                g_patch_page_cache[g_patch_page_cache_count] = page;
                g_patch_page_cache_ok[g_patch_page_cache_count] = ok;
                ++g_patch_page_cache_count;
            }
            return ok;
        }

        // 跳过的站点在启动时会成百上千，全量 LOGW 会把 logd 与主线程一起拖慢。
        // 只留前几条，之后的失败静默（生产环境要求模块正常时不出声）。
        constexpr int kSkipLogBudget = 8;
        std::atomic<int> g_skip_log_budget{kSkipLogBudget};

        bool may_log_skip()
        {
            int remaining = g_skip_log_budget.load(std::memory_order_relaxed);
            while (remaining > 0)
            {
                if (g_skip_log_budget.compare_exchange_weak(remaining, remaining - 1,
                                                            std::memory_order_relaxed))
                    return true;
            }
            return false;
        }

        // 所有 DobbyInstrument 的唯一入口。
        //
        // 目标并不可信：svc 站点来自扫描快照，返回点/入口来自运行期寄存器。这里逐层
        // 验证，任何一层不过就放弃 —— 绝不让 Dobby 往“不可写 / 已消失”的页 memcpy
        // （它不检查 mprotect 与 memcpy 的返回值）。
        //
        // entry_symbol 区分目标的性质：函数入口按“短函数”严格判据（条件分支也算
        // 结束），函数内部的 svc 站点与调用返回点只挡真正的终止指令。
        //
        // 返回 true 表示调用后该地址已装好（含“本来就装过”）。
        bool instrument_with_checks(void *target, dobby_instrument_callback_t handler,
                                    const char *what, bool entry_symbol)
        {
            if (target == nullptr || handler == nullptr)
                return false;

            const uintptr_t address = reinterpret_cast<uintptr_t>(target);
            if ((address & (sizeof(uint32_t) - 1u)) != 0)
            {
                if (may_log_skip())
                    LOGW("syscall hook: skip %s at %p (unaligned)", what, target);
                return false;
            }

            {
                std::lock_guard<std::mutex> lock(g_hook_mutex);
                if (!g_instrumented.insert(target).second)
                    return true;
            }

            // 1. Dobby 改写的 16 字节必须整段落在可读可执行的映射里。
            MemoryRangeState window;
            if (!query_memory_range(address, kInstrumentPatchSize, &window) ||
                !window.fully_mapped || !window.all_executable || !window.all_readable)
            {
                release_instrument_target(target);
                return false;
            }

            // 2. patch 不能越出当前函数。入口地址与函数内部站点要用不同判据：
            //    入口处前 3 条出现任何控制流都说明函数很短（典型：
            //    tee_arm64_read_cntvct 只有 isb;mrs;ret 共 12 字节，patch 会吃掉
            //    tee_arm64_read_cntfrq 的 isb，执行到入口即 SIGILL）；而 svc 站点后面
            //    紧跟 cmn x0,#-4095; b.hi; ret 这种错误处理尾是常态，那里只挡 ret/br/b。
            uint32_t head[4] = {};
            if (read_self_memory(address, head, sizeof(head)) != sizeof(head))
            {
                release_instrument_target(target);
                return false;
            }
            const bool too_short =
                entry_symbol ? is_short_function_head(head) : has_terminator_in_head(head);
            if (too_short)
            {
                if (may_log_skip())
                    LOGW("syscall hook: skip %s at %p (%s within %u bytes; "
                         "would clobber neighbour)",
                         what, target, entry_symbol ? "control flow" : "terminator",
                         static_cast<unsigned>(kInstrumentPatchSize));
                release_instrument_target(target);
                return false;
            }

            // 3. 这一页要能 mprotect 成可写再恢复：只读文件映射会 EACCES。
            if (!page_patchable_cached(address))
            {
                release_instrument_target(target);
                return false;
            }

            // 4. 记下补丁前的首指令与页权限。前者用于事后确认 Dobby 真的写了补丁，
            //    后者用于抵消 Dobby 把页强制改成 r-x（见第 5 步）。
            uint32_t before = 0;
            const bool have_before =
                read_self_memory(address, &before, sizeof(before)) == sizeof(before);
            // 16 字节补丁可能跨页：Dobby 会把改写到的每一页都降成 r-x。
            CodePageProtection pages[kMaxPatchedPages] = {};
            const size_t page_count =
                capture_code_pages(address, kInstrumentPatchSize, pages, kMaxPatchedPages);

            int result = RT_FAILED;
            {
                PatchGuard guard;
                result = DobbyInstrument(target, handler);
            }
            // 5. Dobby 的 DobbyCodePatch 无论成败都返回成功，并且会把目标页强行改成
            //    r-x。原来就是 rwx 的页（JIT、自解压、Mod 的 direct-patch 代码）被
            //    降权后，自己再写回去就是 SIGSEGV。这里用插桩前记录的权限补回去。
            //    失败路径也要恢复：DobbyInstrument 在查重之前就把页降过权了。
            if (page_count != 0)
                restore_code_pages(pages, page_count);

            if (result != RT_SUCCESS)
            {
                LOGW("syscall hook: DobbyInstrument failed for %s at %p", what, target);
                release_instrument_target(target);
                return false;
            }

            uint32_t after = 0;
            if (have_before &&
                read_self_memory(address, &after, sizeof(after)) == sizeof(after) &&
                after == before)
            {
                if (may_log_skip())
                    LOGW("syscall hook: %s at %p looks unpatched after DobbyInstrument",
                         what, target);
                release_instrument_target(target);
                return false;
            }

            return true;
        }

        bool hook_syscall_site(const char * /*source*/, int syscall_number, void *site)
        {
            if (site == nullptr)
                return true;

            // 只插桩“现在就有消费者”的号。理由见 instrument_all_sites_enabled()：
            // 改写站点字节会破坏应用 SO 自带的完整性校验与特征码扫描，而被改写的
            // 那些号如果没有模块关心，运行期也是立刻返回 —— 纯收益为负。
            //
            // -1（静态解不出号）同样默认跳过：它连“现在有没有消费者”都无法判断。
            if (!instrument_all_sites_enabled())
            {
                if (syscall_number < 0)
                    return true;
                if (!is_syscall_intercepted(syscall_number))
                    return true;
            }
            else if (syscall_number < 0 && skip_unknown_sites_enabled())
            {
                // 全量模式下仍可按需排除 -1 站点（A/B 定位补丁副作用）。
                return true;
            }

            // 扫描到安装之间站点可能被改写（别的框架先装、或页被重映射）：
            // 首指令仍是 svc #0 才值得 patch。
            if (!is_syscall_instruction(reinterpret_cast<uintptr_t>(site)))
                return true;

            instrument_with_checks(site, on_syscall_instruction, "svc site",
                                  /*entry_symbol=*/false);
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
            const uintptr_t slot = static_cast<uintptr_t>(context->sp) - sizeof(uintptr_t);
            uintptr_t return_address = 0;
            // 栈可能已经不可读（协程切栈 / 栈已被回收）：直接解引用会崩。
            if (read_self_memory(slot, &return_address, sizeof(return_address)) !=
                sizeof(return_address))
            {
                return 0;
            }
            return return_address;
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
            // 同一个 `bl dlopen` 只装一次由 instrument_with_checks 的登记表保证。
            return instrument_with_checks(site, on_load_return, "loader return site",
                                          /*entry_symbol=*/false);
        }

        void scan_after_load(const char *filename)
        {
            if (filename == nullptr || filename[0] == '\0' || g_in_scan)
                return;
            const SyscallSiteVisitor visitor = g_visitor.load(std::memory_order_acquire);
            if (visitor == nullptr)
                return;
            // 没有任何消费者登记时，扫描只会消耗启动时间（每个应用 SO 都要读一遍
            // 代码段），装出来的站点也不会有回调跑 —— 直接跳过。
            if (!any_intercepted_syscall())
                return;
            g_in_scan = true;
            reset_patch_page_cache();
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
            {
                // install_raw_syscall_hook() 会先登记 visitor 再装入口观察点，正常不会走到
                // 这里；真出现了说明安装顺序被打乱，返回 0 会被上层当成“已扫过”。
                LOGW("syscall hook: %s: no scan visitor registered; scan skipped", wanted_path);
                return 0;
            }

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
                    LOGW("syscall scan: %s never appeared in dl_iterate_phdr within %d ms; scan "
                         "skipped (dlopen failed or the name does not match)",
                         path, (kScanPollAttempts * kScanPollIntervalUs) / 1000);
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

            bool mapped = false;
            // 线程局部而不是栈上：本函数跑在 dlopen 入口回调里，而 dlopen 可能由
            // 栈很小的线程发起（AGENTS_MEMORY §5.4）。
            thread_local char caller_path[PATH_MAX];
            caller_path[0] = '\0';
            for_each_maps_entry([&](const MapsEntry &entry)
                                {
                if (caller < entry.start || caller >= entry.end) return true;
                mapped = true;
                snprintf(caller_path, sizeof(caller_path), "%s", entry.path);
                return false; });
            if (!mapped)
            {
                LOGW("syscall hook: %s(%s): caller %p is not inside any mapping; "
                     "the load result cannot be observed",
                     kind, filename, reinterpret_cast<void *>(caller));
                return;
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
            // 没有消费者时不需要知道加载结果：返回点插桩会改写调用方（应用 SO）
            // 的代码字节，而扫描出来的站点也不会有回调跑。
            if (!any_intercepted_syscall())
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
            // 同 on_dlopen_enter：没有消费者就不碰返回点。
            if (!any_intercepted_syscall())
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
                return;

            // 先让同步观察者动手：它们要在「so 已被调用方拿到手、但还没被用」这
            // 一刻就把自己那一侧的准备工作做完（镜像索引、svc 站点插桩等）。框架
            // 自己的 svc 扫描跟随其后，两者互不依赖。
            dispatch_library_load_observers(path);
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

        // 入口符号（dlopen / android_dlopen_ext）必须解析到系统 linker/libc 的映射里。
        // 虚拟化环境（BlackBox 等）下 dlsym(RTLD_DEFAULT, "dlopen") 可能被 guest so
        // 的桩污染，返回 guest so 里某个短函数（例如 libduckdetector.so 的
        // tee_arm64_read_cntvct），对那里下 16 字节 patch 会跨函数改写，SIGILL。
        bool target_in_system_mapping(uintptr_t address)
        {
            bool found = false;
            for_each_maps_entry([&](const MapsEntry &entry)
                                {
                if (address < entry.start || address >= entry.end) return true;
                found = true;
                // 允许系统库 / linker / libc；拒绝应用目录与框架自有目录。
                if (entry.path[0] == '/') {
                    const bool system = is_system_library_path(entry.path);
                    const bool app = is_app_so_path(entry.path);
                    if (!system || app)
                        found = false;
                } else {
                    // 匿名映射：入口符号不该落在这里。
                    found = false;
                }
                return false; });
            return found;
        }

        bool instrument_entry(void *target, const char *symbol,
                              dobby_instrument_callback_t handler)
        {
            if (target == nullptr || symbol == nullptr || handler == nullptr)
                return false;

            const uintptr_t address = reinterpret_cast<uintptr_t>(target);
            if (!target_in_system_mapping(address))
            {
                LOGW("syscall hook: %s resolved to %p which is not inside a system "
                     "library mapping; refusing to instrument (guest so hijack?)",
                     symbol, target);
                return false;
            }

            return instrument_with_checks(target, handler, symbol, /*entry_symbol=*/true);
        }

        int install_loader_watch()
        {
            // 幂等：已经装上的入口不再重复 patch（Dobby 会拒绝，日志也容易误导）。
            if (!g_dlopen_watched)
            {
                g_dlopen_watched = instrument_entry(resolve_symbol("dlopen"), "dlopen",
                                                    on_dlopen_enter);
            }
            if (!g_android_dlopen_ext_watched)
            {
                g_android_dlopen_ext_watched = instrument_entry(
                    resolve_symbol("android_dlopen_ext"), "android_dlopen_ext",
                    on_android_dlopen_ext_enter);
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

    bool register_library_load_observer(LibraryLoadObserver observer)
    {
        if (observer == nullptr)
            return false;

        std::lock_guard<std::mutex> lock(g_library_load_observer_mutex);
        const int count = g_library_load_observer_count.load(std::memory_order_relaxed);
        for (int i = 0; i < count; ++i)
        {
            if (g_library_load_observers[i] == observer)
                return true; // 幂等注册
        }
        if (count >= kMaxLibraryLoadObservers)
        {
            LOGW("syscall hook: library load observer table full (%d), observer not registered",
                 kMaxLibraryLoadObservers);
            return false;
        }

        g_library_load_observers[count] = observer;
        // release：读侧先 acquire 计数，计数可见时表项一定已写完。
        g_library_load_observer_count.store(count + 1, std::memory_order_release);
        return true;
    }

    // ---------------------------------------------------------------------------
    // 安装 / 入口
    // ---------------------------------------------------------------------------

    int install_raw_syscall_hook()
    {
        std::lock_guard<std::mutex> lock(g_install_mutex);

        // 先登记扫描回调，再装加载入口观察点：dlopen 返回点随时可能触发
        // scan_after_load() / 后台线程，它们只从 g_visitor 取回调，取不到就整条路径
        // 静默跳过（表现为“钩子装上了，却一个 svc 站点都没扫过”）。
        g_visitor.store(hook_syscall_site, std::memory_order_release);

        // 登记 mprotect 位、登记其按需安装入口、按需装 libc hook、装 open 打印 ——
        // 具体语义都在 syscall/hooks/ 里，这里只调用装配点（幂等）。
        hooks::install_hooks();

        if (g_hooks_installed)
            return g_hooks_count;

        int installed = 0;
        {
            // 安装期间 Dobby 自己会改页属性、写代码，先挂起加载事件处理。
            SuspendGuard suspend_guard;
            // 加载入口只装观察点，不改写 dlopen 本身：bionic 的 caller_addr 不受影响。
            installed = install_loader_watch();
            g_hooks_installed = installed > 0;
        }
        // 只有加载入口装上了才算“可用”：mprotect 装失败不影响应用 so 扫描，
        // 而加载入口装失败时（例如被别的框架先 patch 了）允许下次再试。
        g_hooks_count = installed;

        if (skip_unknown_sites_enabled())
        {
            LOGW("syscall hook: BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1: svc sites whose number "
                 "cannot be decoded statically are NOT instrumented (diagnostic mode)");
        }
        if (instrument_all_sites_enabled())
        {
            LOGW("syscall hook: BOX_VM_SYSCALL_INSTRUMENT_ALL=1: every svc site in application "
                 "SO files is instrumented (diagnostic mode; rewrites application code bytes)");
        }

        return installed;
    }

    void preload_init()
    {
        load_all_executive_mem_syscall_hook_from_env();

        install_raw_syscall_hook();

        // 没有任何消费者登记时不必扫描：扫描只会在应用 SO 的代码段上白跑一遍，
        // 装出来的站点也永远不会被回调（见 scan_after_load 的同名判断）。
        if (!any_intercepted_syscall())
            return;

        if (is_android_java_process())
        {
            reset_patch_page_cache();
            record_virtual_application_libraries(hook_syscall_site);
            return;
        }

        reset_patch_page_cache();
        scan_main_executable(hook_syscall_site);
    }

} // namespace box::syscall_hook
