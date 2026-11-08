#include "link_registry.h"

#include <mutex>
#include <utility>

#include "log.h"

namespace box::link
{
    namespace
    {

        // 与 preload.cpp 同样的理由：这个容器会被 LD_PRELOAD 进访客进程，静态析构器
        // 在 fork 出来的父子进程里各跑一遍会踩 bionic 的 FORTIFY（
        // "pthread_mutex_destroy called on a destroyed mutex" → 退出码 134）。
        // 泄漏一个 map 的代价可以忽略。
        using Entry = std::pair<int32_t, Handler>;

        std::mutex &registry_mutex()
        {
            static std::mutex *mutex = new std::mutex();
            return *mutex;
        }

        std::vector<Entry> &registry()
        {
            static std::vector<Entry> *entries = new std::vector<Entry>();
            return *entries;
        }

        Entry *find_locked(int32_t function_id)
        {
            for (Entry &entry : registry())
            {
                if (entry.first == function_id)
                {
                    return &entry;
                }
            }
            return nullptr;
        }

    } // namespace

    bool register_handler(int32_t function_id, Handler handler)
    {
        if (handler == nullptr)
        {
            return false;
        }
        std::lock_guard<std::mutex> lock(registry_mutex());
        Entry *existing = find_locked(function_id);
        if (existing != nullptr)
        {
            LOGW("link: handler for function %d replaced", function_id);
            existing->second = handler;
            return true;
        }
        registry().emplace_back(function_id, handler);
        return false;
    }

    bool dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                          std::vector<uint8_t> *reply)
    {
        // 取 handler 时不持锁调用：handler 里可能再次注册/注销函数，持锁会自锁。
        Handler handler = nullptr;
        {
            std::lock_guard<std::mutex> lock(registry_mutex());
            Entry *entry = find_locked(function_id);
            if (entry != nullptr)
            {
                handler = entry->second;
            }
        }
        if (handler == nullptr)
        {
            LOGW("link: no handler registered for function %d", function_id);
            return false;
        }

        // 空载荷时给一个非空指针：业务侧通常直接 data[0] 读，传 nullptr 容易踩空。
        static const uint8_t kEmpty = 0;
        const bool ok = handler(data != nullptr ? data : &kEmpty, size, reply);
        if (!ok && reply != nullptr)
        {
            reply->clear();
        }
        return ok;
    }

} // namespace box::link
