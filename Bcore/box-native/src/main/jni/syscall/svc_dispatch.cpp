#include "svc_dispatch.h"

#include <atomic>
#include <cstdint>
#include <mutex>

#include "../log.h"

namespace box::syscall_hook
{
    namespace
    {

        // 消费者位图。value-initialize 成 0（std::atomic 的默认构造不写值，
        // 所以这里必须用 {}）。
        std::atomic<uint64_t> g_intercepted_syscalls[kSyscallMaskBits / 64] = {};

        struct SvcObserverEntry
        {
            int syscall_number = -1;
            SvcObserver observer = nullptr;
        };

        // 观察者表很小（kMaxSvcObservers），注册发生在初始化阶段，用“先写内容、
        // 再 release 递增计数”的方式发布，读侧只用 acquire 加载计数即可无锁遍历。
        SvcObserverEntry g_svc_observers[kMaxSvcObservers];
        std::atomic<int> g_svc_observer_count{0};
        std::mutex g_svc_observer_mutex;

    } // namespace

    void mark_syscall_intercepted(int syscall_number)
    {
        if (syscall_number < 0 || syscall_number >= kSyscallMaskBits)
        {
            return;
        }
        const uint64_t bit = uint64_t(1) << (syscall_number % 64);
        g_intercepted_syscalls[syscall_number / 64].fetch_or(bit, std::memory_order_release);
    }

    bool is_syscall_intercepted(int syscall_number)
    {
        if (syscall_number < 0 || syscall_number >= kSyscallMaskBits)
        {
            return false;
        }
        const uint64_t bit = uint64_t(1) << (syscall_number % 64);
        return (g_intercepted_syscalls[syscall_number / 64].load(std::memory_order_acquire) &
                bit) != 0;
    }

    bool register_svc_observer(int syscall_number, SvcObserver observer)
    {
        if (observer == nullptr || syscall_number < 0)
        {
            return false;
        }

        std::lock_guard<std::mutex> lock(g_svc_observer_mutex);
        const int count = g_svc_observer_count.load(std::memory_order_relaxed);
        for (int i = 0; i < count; ++i)
        {
            if (g_svc_observers[i].syscall_number == syscall_number &&
                g_svc_observers[i].observer == observer)
            {
                // 幂等注册也要保证位图已经收录：第一次注册可能因为表满而失败过，
                // 这里重新登记一次是廉价的。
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
        // release：读侧先 acquire 计数，计数可见时上面对应的表项一定已经写完。
        g_svc_observer_count.store(count + 1, std::memory_order_release);

        // 登记消费者位：之后所有（包括已经装过的）svc 站点在运行期命中这个号时
        // 才会真正走到 dispatch，未登记的号仍然是一条位图查询就返回。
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
            {
                continue;
            }
            entry.observer(site, context);
        }
    }

} // namespace box::syscall_hook
