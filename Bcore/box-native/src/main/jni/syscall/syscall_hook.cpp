#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall_hook.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <sys/syscall.h>

#include <dobby.h>

#include "../log.h"
#include "BinarySyscallFinder.h"
#include "hooks/hooks.h"
#include "loader_watch.h"
#include "maps_util.h"
#include "patch_lock.h"
#include "svc_dispatch.h"
#include "syscall_scan.h"

namespace box::syscall_hook
{
    namespace
    {

        // ---------------------------------------------------------------------------
        // 状态
        // ---------------------------------------------------------------------------

        // DobbyInstrument 在站点处改写/重定位的字节数上限（分支指令 + 被搬运的
        // 后续指令共 16 字节）。站点所在的这 16 字节必须落在同一个可执行映射里。
        constexpr size_t kInstrumentPatchSize = 16;

        // 诊断开关：只跳过“静态解不出号”的站点（-1）。
        //
        // 默认关闭：-1 站点正是应用内联封装 syscall 时唯一能覆盖到的部分，属于本模块
        // 的核心能力。留着这个开关只是为了 A/B 定位“某个 so 打补丁后行为异常”时，
        // 究竟是不是这些补丁引起的（设 BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1 重跑）。
        bool skip_unknown_sites_enabled()
        {
            static const bool enabled = []() {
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
        // syscall 扫描 visitor
        // ---------------------------------------------------------------------------

        void on_syscall_instruction(void *address, DobbyRegisterContext *context);

        bool hook_syscall_site(const char *source, int syscall_number, void *site)
        {
            if (site == nullptr)
            {
                return true;
            }

            // 安装阶段不做号过滤：每一个 svc 站点都装。
            //
            // 应用经常把 syscall 封装成内联汇编、或者用自定义的调用约定绕开 libc，
            // 这类站点的号要么只能运行期从 x8 读出来（scanner 记为 -1），要么虽然
            // 静态可解但当前没人登记 —— 但只要现在漏装，之后有模块 register_svc_observer
            // 也覆盖不到已扫描过的 so（扫描按文件去重）。所以统一装上，运行期由
            // on_syscall_instruction 查位图决定要不要处理。
            //
            // 仅诊断用（见 skip_unknown_sites_enabled）。
            if (syscall_number < 0 && skip_unknown_sites_enabled())
            {
                LOGD("syscall hook: skip %s at %p (unknown static syscall number, diagnostic mode)",
                     source != nullptr ? source : "?", site);
                return true;
            }

            {
                std::lock_guard<std::mutex> lock(g_hook_mutex);
                if (!g_hooked_sites.emplace(site, source != nullptr ? source : "").second)
                {
                    return true;
                }
            }

            // DobbyInstrument 会在站点处改写 kInstrumentPatchSize 字节（分支 + 被
            // 重定位覆盖的后续指令），并只按首地址所在页改页属性。这段窗口必须落在
            // 同一个可执行映射里：跨到下一页（数据页或空洞）时，补丁会写到不相干的
            // 页上。
            //
            // 窗口没有跨 4KB 边界时不必查 maps：站点是 scan_memory_range 从已校验的
            // 可执行区间里找出来的，同一页内必然仍是可执行映射；而 4KB 的整数倍一定
            // 也是 16KB/64KB 页的边界，所以这个判断在更大的页上也成立（按 4KB 判断
            // 只会多查，不会漏查）。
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

            // DobbyInstrument 会改写目标页的页表项并共用 Dobby 内部的执行内存池，
            // 不是线程安全的：加载线程和后台扫描线程可能同时走到这里（见 patch_lock.h）。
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
                return true;
            }

            // LOGD("syscall hook: instrumented %s at %p (static syscall #%d)",
            //      source != nullptr ? source : "?", site, syscall_number);
            return true;
        }

        void on_syscall_instruction(void *address, DobbyRegisterContext *context)
        {
            if (context == nullptr)
            {
                return;
            }

            const int syscall_number = static_cast<int>(context->general.regs.x8);

            // 安装是全量的，这里才是唯一的决策点：没有任何模块登记过这个号，就
            // 立刻返回，relay 会继续执行原指令。快路径代价只有一次 acquire 加载
            // 加一次位与。
            if (!is_syscall_intercepted(syscall_number))
            {
                return;
            }

            // 具体 syscall 的语义全部在 hooks/ 里，根目录只负责分派。
            if (syscall_number == static_cast<int>(__NR_mprotect))
            {
                hooks::on_mprotect_syscall(address, context);
            }

            // 观察者表里可能登记了多个号，dispatch 内部再按号匹配一次。
            dispatch_svc_observers(syscall_number, address, context);
        }

        // ---------------------------------------------------------------------------
        // 安装
        // ---------------------------------------------------------------------------

        class SuspendGuard
        {
        public:
            SuspendGuard() { loader_watch::suspend(); }
            ~SuspendGuard() { loader_watch::resume(); }

            SuspendGuard(const SuspendGuard &) = delete;
            SuspendGuard &operator=(const SuspendGuard &) = delete;
        };

    } // namespace

    int install_raw_syscall_hook()
    {
        std::lock_guard<std::mutex> lock(g_install_mutex);

        // 注册 226 的“已登记”位、登记 mprotect 的按需安装入口、按需装 libc
        // mprotect hook、装 open 打印 —— 具体语义都在 syscall/hooks/ 里，
        // 这里只调用装配点。安装是幂等的，重复调用没有副作用。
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

            // 加载入口只装 DobbyInstrument 观察点，不改写 dlopen 本身。
            // 这是它与 inline hook 的根本区别：bionic 的 caller_addr 不受影响。
            const int watchers = loader_watch::install(hook_syscall_site);
            installed += watchers;
            g_hooks_installed = watchers > 0;
        }

        g_hooks_count = installed;

        // 只有加载入口观察点装上了才算“可用”：mprotect 装失败不影响应用 so 扫描，
        // 而加载入口装失败时（例如被别的框架先 patch 了）允许下次再试。
        LOGI("syscall hook: installed %d hook(s) (loader entry=%d mprotect=%s)",
             installed, g_hooks_installed ? 1 : 0,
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
