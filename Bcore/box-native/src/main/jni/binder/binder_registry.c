#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "binder/binder_registry.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

#include "log.h"

// 发布模型：先写好 table[index] 的字段，再以 release 语义把 count 推到 index + 1。
// 读侧 acquire 读 count，因此看到 count > i 时 table[i] 必然已完整可见。
//
// 这条依赖顺序是这里唯一需要小心的地方：不要为了省一次 store 把 count 提前。
static box_binder_interface_t g_table[BOX_BINDER_MAX_INTERFACES];
static _Atomic(size_t) g_count = 0;

// 只保护「登记」这一段（Java 初始化线程串行调用，但登记表本身不假设单线程）。
// 查找侧完全不走这把锁 —— 它跑在 binder 线程的热路径上。
static pthread_mutex_t g_add_mutex = PTHREAD_MUTEX_INITIALIZER;

size_t box_binder_registry_count(void) {
    return atomic_load_explicit(&g_count, memory_order_acquire);
}

ptrdiff_t box_binder_registry_add(const char *descriptor, void *java_token) {
    if (descriptor == NULL || descriptor[0] == '\0') {
        LOGE("binder: refusing to register an empty interface descriptor");
        return -1;
    }
    const size_t length = strlen(descriptor);
    if (length >= BOX_BINDER_MAX_DESCRIPTOR) {
        LOGE("binder: descriptor too long (%zu >= %d): %s", length, BOX_BINDER_MAX_DESCRIPTOR,
             descriptor);
        return -1;
    }

    pthread_mutex_lock(&g_add_mutex);

    ptrdiff_t result = -1;
    const size_t count = atomic_load_explicit(&g_count, memory_order_acquire);

    for (size_t i = 0; i < count; ++i) {
        if (strcmp(g_table[i].descriptor, descriptor) == 0) {
            // 已登记：令牌以第一次为准。进程内同一个描述符的 jstring 语义相同，
            // 但保持「登记后不再变」更容易推理。
            result = (ptrdiff_t) i;
            goto done;
        }
    }

    if (count >= BOX_BINDER_MAX_INTERFACES) {
        LOGE("binder: interface table is full (%d); ignoring %s", BOX_BINDER_MAX_INTERFACES,
             descriptor);
        goto done;
    }

    {
        box_binder_interface_t *entry = &g_table[count];
        memcpy(entry->descriptor, descriptor, length + 1);
        entry->java_token = java_token;
        atomic_store_explicit(&g_count, count + 1, memory_order_release);
    }
    result = (ptrdiff_t) count;

done:
    pthread_mutex_unlock(&g_add_mutex);
    return result;
}

const box_binder_interface_t *box_binder_registry_find(const char *descriptor) {
    if (descriptor == NULL || descriptor[0] == '\0') {
        return NULL;
    }
    const size_t count = atomic_load_explicit(&g_count, memory_order_acquire);
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(g_table[i].descriptor, descriptor) == 0) {
            return &g_table[i];
        }
    }
    return NULL;
}
