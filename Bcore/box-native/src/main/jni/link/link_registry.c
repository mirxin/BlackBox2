// 通用「互相调用对方 native 函数」的函数表。
//
// 两端各有一份（进程私有）：子进程注册自己的函数，服务进程通过 link 通道用
// functionId 调用；反向同理。函数表本身不跨进程共享 —— 跨进程只传 functionId 与一段
// 不透明字节，含义由两侧注册的 handler 约定。

#include "link/link.h"

#include <pthread.h>
#include <stdlib.h>

#include "log.h"

// 与 preload.c 同样的理由：本库会被 LD_PRELOAD 进访客进程，静态析构器在 fork 出来
// 的父子进程里各跑一遍会踩 bionic 的 FORTIFY（"pthread_mutex_destroy called on a
// destroyed mutex" → 退出码 134）。泄漏一个函数表的代价可以忽略。
//
// C: 旧实现用函数内 static 的 std::mutex* / std::vector<Entry>*（heap-new 且永不析构）。
//    C 里锁改成文件作用域的 PTHREAD_MUTEX_INITIALIZER —— 它同样没有析构器，行为等价；
//    表改成 malloc 出来的数组，同样永不释放（理由见上）。

typedef struct link_registry_entry {
    int32_t function_id;
    box_link_handler_t handler;
} link_registry_entry_t;

static pthread_mutex_t g_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static link_registry_entry_t *g_registry = NULL;
static size_t g_registry_count = 0;
static size_t g_registry_capacity = 0;

// C: 旧实现的 emplace_back 会抛 bad_alloc；C 里返回 false，register_handler 把它
//    当成「注册失败」上报给调用方。
static bool registry_reserve_locked(size_t wanted) {
    if (wanted <= g_registry_capacity) {
        return true;
    }
    size_t next = g_registry_capacity == 0 ? 8 : g_registry_capacity * 2;
    while (next < wanted) {
        next *= 2;
    }
    link_registry_entry_t *entries =
            (link_registry_entry_t *)realloc(g_registry, next * sizeof(*entries));
    if (entries == NULL) {
        LOGE("link: out of memory growing the handler table");
        return false;
    }
    g_registry = entries;
    g_registry_capacity = next;
    return true;
}

static link_registry_entry_t *find_locked(int32_t function_id) {
    for (size_t i = 0; i < g_registry_count; ++i) {
        if (g_registry[i].function_id == function_id) {
            return &g_registry[i];
        }
    }
    return NULL;
}

bool box_link_register_handler(int32_t function_id, box_link_handler_t handler) {
    if (handler == NULL) {
        return false;
    }
    pthread_mutex_lock(&g_registry_mutex);
    link_registry_entry_t *existing = find_locked(function_id);
    if (existing != NULL) {
        LOGW("link: handler for function %d replaced", function_id);
        existing->handler = handler;
        pthread_mutex_unlock(&g_registry_mutex);
        return true;
    }
    if (!registry_reserve_locked(g_registry_count + 1)) {
        pthread_mutex_unlock(&g_registry_mutex);
        return false;
    }
    g_registry[g_registry_count].function_id = function_id;
    g_registry[g_registry_count].handler = handler;
    ++g_registry_count;
    pthread_mutex_unlock(&g_registry_mutex);
    return false;
}

bool box_link_dispatch_handler(int32_t function_id, const uint8_t *data, size_t size,
                               box_buf_t *reply) {
    // 取 handler 时不持锁调用：handler 里可能再次注册函数，持锁会自锁。
    box_link_handler_t handler = NULL;
    pthread_mutex_lock(&g_registry_mutex);
    link_registry_entry_t *entry = find_locked(function_id);
    if (entry != NULL) {
        handler = entry->handler;
    }
    pthread_mutex_unlock(&g_registry_mutex);

    if (handler == NULL) {
        LOGW("link: no handler registered for function %d", function_id);
        return false;
    }

    // 空载荷时给一个非空指针：业务侧通常直接 data[0] 读，传 NULL 容易踩空。
    static const uint8_t k_empty = 0;
    const bool ok = handler(data != NULL ? data : &k_empty, size, reply);
    if (!ok && reply != NULL) {
        // C: 旧实现是 reply->clear()；box_buf_reset 语义相同（size 归零，容量保留）。
        box_buf_reset(reply);
    }
    return ok;
}
