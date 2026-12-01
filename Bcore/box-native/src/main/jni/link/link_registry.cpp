// 通用「互相调用对方 native 函数」的函数表。
//
// 两端各有一份（进程私有）：子进程注册自己的函数，服务进程通过 link 通道用
// functionId 调用；反向同理。函数表本身不跨进程共享 —— 跨进程只传 functionId 与一段
// 不透明字节，含义由两侧注册的 handler 约定。

#include "link/link.h"

#include <mutex>
#include <utility>

#include "log.h"

namespace box {
namespace {

using Entry = std::pair<int32_t, Link::Handler>;

// 与 preload.cpp 同样的理由：本库会被 LD_PRELOAD 进访客进程，静态析构器在 fork 出来
// 的父子进程里各跑一遍会踩 bionic 的 FORTIFY（"pthread_mutex_destroy called on a
// destroyed mutex" → 退出码 134）。泄漏一个函数表的代价可以忽略。
std::mutex &registry_mutex() {
    static std::mutex *mutex = new std::mutex();
    return *mutex;
}

std::vector<Entry> &registry() {
    static std::vector<Entry> *entries = new std::vector<Entry>();
    return *entries;
}

Entry *find_locked(int32_t function_id) {
    for (Entry &entry : registry()) {
        if (entry.first == function_id) {
            return &entry;
        }
    }
    return nullptr;
}

} // namespace

bool Link::register_handler(int32_t function_id, Handler handler) {
    if (handler == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(registry_mutex());
    Entry *existing = find_locked(function_id);
    if (existing != nullptr) {
        LOGW("link: handler for function %d replaced", function_id);
        existing->second = handler;
        return true;
    }
    registry().emplace_back(function_id, handler);
    return false;
}

bool Link::dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                            std::vector<uint8_t> *reply) {
    // 取 handler 时不持锁调用：handler 里可能再次注册函数，持锁会自锁。
    Handler handler = nullptr;
    {
        std::lock_guard<std::mutex> lock(registry_mutex());
        Entry *entry = find_locked(function_id);
        if (entry != nullptr) {
            handler = entry->second;
        }
    }
    if (handler == nullptr) {
        LOGW("link: no handler registered for function %d", function_id);
        return false;
    }

    // 空载荷时给一个非空指针：业务侧通常直接 data[0] 读，传 nullptr 容易踩空。
    static const uint8_t kEmpty = 0;
    const bool ok = handler(data != nullptr ? data : &kEmpty, size, reply);
    if (!ok && reply != nullptr) {
        reply->clear();
    }
    return ok;
}

} // namespace box
