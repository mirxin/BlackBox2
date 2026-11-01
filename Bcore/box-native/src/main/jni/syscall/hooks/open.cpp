#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hooks.h"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include "../../log.h"
#include "../syscall_hook.h"

// 打印进程打开的文件。
//
// 走 svc 级观察点（不 hook libc open/openat）：登记 __NR_openat / __NR_openat2
// 之后，应用 so 里这两个号的 svc #0 站点才会被插桩（hook_syscall_site 按消费者
// 选择），运行期分派器按 x8 命中后回调。优点是不动 libc、不影响命名空间解析，
// 也不依赖应用是否用了 FORTIFY 的 openat2。
//
// 注意这个功能默认关闭（kDefaultLogLimit = 0）：登记 openat 会让应用 SO 里大量
// svc 站点被改写，可能破坏应用自带的完整性校验与特征码扫描。排查时才用
// BOX_VM_LOG_OPEN=<n> 或 all 显式打开。
//
// 注意：DobbyInstrument 的语义是“先回调、再在重定位代码里执行原 svc”，
// 观察者改不了 syscall 的返回值，只能看、只能改寄存器。要“伪造返回值”需要
// 自建 trampoline，不在本文件范围内。因此这里打印的是**调用前**的意图：
// 最终可能因为 ENOENT/EACCES 失败，也会先打一行。

namespace box::syscall_hook::hooks
{
    namespace
    {

        // 打印上限：默认关闭。
        //
        // 这个功能是诊断用的，但代价不小：注册 __NR_openat 观察者意味着 openat 的
        // svc 站点会被允许插桩（见 hook_syscall_site 的“按消费者选择”），而应用 SO
        // 里 openat 的站点数量极大，而且插桩会改写这些代码字节，破坏应用自带的
        // 完整性校验 / AOB 特征码扫描。生产环境模块本该完全静默，所以默认 0 次，
        // 需要排查时用 BOX_VM_LOG_OPEN=<n> 或 all 显式打开。
        constexpr int kDefaultLogLimit = 0;

        // 路径最长只拷这么多：内核给的路径 ≤ PATH_MAX，截断只为控制栈占用。
        constexpr size_t kMaxPathBytes = 256;

        std::atomic<int> g_log_limit{kDefaultLogLimit};
        std::atomic<int> g_logged{0};
        std::atomic<bool> g_limit_reported{false};

        // 日志输出可能间接触发 open（liblog 自己的文件轮转等），避免递归。
        thread_local bool g_in_open_log = false;

        // 读取上限配置，只在安装时读一次（每 2ms 读 getenv 没有意义）。
        void load_log_limit()
        {
            const char *value = getenv("BOX_VM_LOG_OPEN");
            if (value == nullptr || value[0] == '\0')
            {
                return;
            }
            if (strcmp(value, "0") == 0)
            {
                g_log_limit.store(0, std::memory_order_relaxed);
                return;
            }
            if (strcmp(value, "all") == 0)
            {
                g_log_limit.store(-1, std::memory_order_relaxed);
                return;
            }
            const int parsed = atoi(value);
            if (parsed >= 0)
            {
                g_log_limit.store(parsed, std::memory_order_relaxed);
            }
        }

        bool should_log()
        {
            const int limit = g_log_limit.load(std::memory_order_relaxed);
            if (limit < 0)
            {
                return true;
            }
            const int index = g_logged.fetch_add(1, std::memory_order_relaxed);
            if (index == limit && !g_limit_reported.exchange(true, std::memory_order_relaxed))
            {
                LOGI("open: log limit %d reached, further opens are not printed "
                     "(set BOX_VM_LOG_OPEN=all to keep logging)", limit);
            }
            return index < limit;
        }

        // 路径指针来自应用，可能非法（已释放、越界、指向未映射页）。直接
        // strnlen 会 SIGSEGV，这里用 process_vm_readv 读自己的地址空间：
        // 非法地址只会返回 EFAULT。
        bool safe_path_copy(const char *path, char *out, size_t capacity)
        {
            out[0] = '\0';
            if (path == nullptr || capacity < 2)
            {
                return false;
            }

#if defined(SYS_process_vm_readv)
            struct iovec local = {out, capacity - 1};
            struct iovec remote = {const_cast<char *>(path), capacity - 1};
            const long bytes = syscall(SYS_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
            if (bytes <= 0)
            {
                return false;
            }
            out[bytes] = '\0';
            return true;
#else
            // 没有 process_vm_readv 的平台退化为直接拷贝（调用方已在可读性上做过
            // 判断时才安全，这里只是保底）。
            strncpy(out, path, capacity - 1);
            out[capacity - 1] = '\0';
            return true;
#endif
        }

        void observe_open(const char *name, void *site, int dirfd, int flags, const char *path)
        {
            if (g_in_open_log)
            {
                return;
            }
            g_in_open_log = true;

            if (should_log())
            {
                char buffer[kMaxPathBytes] = {};
                if (safe_path_copy(path, buffer, sizeof(buffer)))
                {
                    if (flags >= 0)
                    {
                        LOGI("open: %s at %p: dirfd=%d flags=0x%x \"%s\"",
                             name, site, dirfd, flags, buffer);
                    }
                    else
                    {
                        LOGI("open: %s at %p: dirfd=%d \"%s\"", name, site, dirfd, buffer);
                    }
                }
                else
                {
                    LOGI("open: %s at %p: dirfd=%d <unreadable path %p>",
                         name, site, dirfd, static_cast<const void *>(path));
                }
            }

            g_in_open_log = false;
        }

        // openat(dirfd, path, flags, mode)：x0=dirfd x1=path x2=flags。
        void on_openat_syscall(void *site, DobbyRegisterContext *context)
        {
            if (context == nullptr)
            {
                return;
            }
            observe_open("openat", site,
                         static_cast<int>(context->general.regs.x0),
                         static_cast<int>(context->general.regs.x2),
                         reinterpret_cast<const char *>(context->general.regs.x1));
        }

        // openat2(dirfd, path, struct open_how *, size)：x2 是指针，不能解引用
        // （应用可控、可能非法），所以只打印 dirfd 和路径。
        void on_openat2_syscall(void *site, DobbyRegisterContext *context)
        {
            if (context == nullptr)
            {
                return;
            }
            observe_open("openat2", site,
                         static_cast<int>(context->general.regs.x0),
                         -1,
                         reinterpret_cast<const char *>(context->general.regs.x1));
        }

#if defined(__NR_open)
        // 32 位 / x86 等平台还有独立的 open(path, flags, mode)。
        void on_open_syscall(void *site, DobbyRegisterContext *context)
        {
            if (context == nullptr)
            {
                return;
            }
            observe_open("open", site, AT_FDCWD,
                         static_cast<int>(context->general.regs.x1),
                         reinterpret_cast<const char *>(context->general.regs.x0));
        }
#endif

    } // namespace

    void install_open_log()
    {
        static std::once_flag once;
        std::call_once(once, []() {
            load_log_limit();

            const int limit = g_log_limit.load(std::memory_order_relaxed);
            if (limit == 0)
            {
                // 默认路径：不登记观察者，openat 的 svc 站点因此不会被插桩
                // （见 hook_syscall_site 的“按消费者选择”）。
                //
                // 默认静默：模块正常时不该在 logcat 留字（AGENTS_MEMORY §2）。
                // 只有显式设了 BOX_VM_LOG_OPEN=0 的人才是主动关闭，那种情况回一行。
                const char *value = getenv("BOX_VM_LOG_OPEN");
                if (value != nullptr && value[0] != '\0')
                {
                    LOGI("open: file open logging disabled by BOX_VM_LOG_OPEN");
                }
                return;
            }

            if (!register_svc_observer(static_cast<int>(__NR_openat), &on_openat_syscall))
            {
                LOGW("open: unable to register svc observer for openat");
                return;
            }

#if defined(__NR_openat2)
            if (!register_svc_observer(static_cast<int>(__NR_openat2), &on_openat2_syscall))
            {
                LOGW("open: unable to register svc observer for openat2");
            }
#endif

#if defined(__NR_open)
            register_svc_observer(static_cast<int>(__NR_open), &on_open_syscall);
#endif

            LOGI("open: file open logging enabled (limit=%d, BOX_VM_LOG_OPEN=0 disables)",
                 limit);
        });
    }

} // namespace box::syscall_hook::hooks
