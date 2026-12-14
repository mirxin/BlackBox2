#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "binder/binder.h"

#include <stdatomic.h>

#include "binder/binder_hook.h"
#include "binder/binder_java.h"
#include "binder/binder_registry.h"
#include "log.h"

// 对外 API。这一层的职责只有三件事：
//   1. 把「attach Java → 装 hook」合起来，让调用方一句 box_binder_install() 就够；
//   2. 把「登记描述符」翻译成「注册表插入 + 造 Java 令牌」；
//   3. 暴露统计与只读查询，方便排查「为什么这条没被拦」。
//
// 所有函数都假设调用来自 Java 初始化线程（attach / 登记都在那一侧），热路径只有
// 注册表查找与 hook 槽，不经过本文件。

bool box_binder_install(void) {
    // Java 桥必须先 attach：attach 需要 JNIEnv，只有 Java 线程调得动
    // （box_binder_java_attach）。顺序也不能换 —— hook 装好后热路径第一判就是
    // java_available，没有它每条事务都会白解一遍事务头再放弃。
    if (!box_binder_java_available()) {
        LOGE("binder: box_binder_install() requires the java bridge; "
             "attach it from Java first");
        return false;
    }
    return box_binder_hook_install();
}

bool box_binder_installed(void) {
    return box_binder_hook_ready() && box_binder_java_available();
}

bool box_binder_register_interface(const char *descriptor) {
    if (!box_binder_java_available()) {
        LOGE("binder: cannot register %s before the java bridge is attached",
             descriptor != NULL ? descriptor : "(null)");
        return false;
    }

    void *token = box_binder_java_new_token(descriptor);
    if (token == NULL) {
        LOGE("binder: unable to allocate the java token for %s",
             descriptor != NULL ? descriptor : "(null)");
        return false;
    }

    if (box_binder_registry_add(descriptor, token) < 0) {
        return false;
    }
    LOGI("binder: registered interface %s", descriptor);
    return true;
}

size_t box_binder_interface_count(void) {
    return box_binder_registry_count();
}

void box_binder_get_stats(box_binder_stats_t *out) {
    if (out == NULL) {
        return;
    }
    // 四个计数器分别读，不保证是同一瞬间的一致快照 —— 统计只用于排查，不值得为它加锁。
    box_binder_stats_snapshot(&out->transacts, &out->parsed, &out->matched,
                              &out->intercepted);
}
