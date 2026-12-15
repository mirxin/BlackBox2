#ifndef BOX_BINDER_BINDER_REGISTRY_H
#define BOX_BINDER_BINDER_REGISTRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "binder/binder_parcel.h"

#ifdef __cplusplus
extern "C" {
#endif

// 「描述符 → 登记项」表。
//
// 读侧在 IPCThreadState::transact 的热路径上（每一笔 binder 调用都会经过），
// 所以设计成：定长静态数组 + 单调发布的计数，读**无锁、无分配**，写只在初始化阶段发生。
// 登记项永不删除、永不重排 —— 正在读的线程可能持有指向某个元素的指针。
//
// 为什么不做哈希表：登记项是「一个服务一条」，几十条量级，线性 strcmp 比算哈希更省 ——
// 每条目的描述符首字符分散度不低，命中时几条 memcmp 就结束。真到几百条再换，
// 届时也用同样的「发布后只读」模型。
//
// 容量 128：`hook/proxies` 全量迁到 native 拦截后的实际登记数（约 70 条）留一倍余量。
// **改这个数必须同步改 Java 侧 `NativeBinderRegistry.INTERFACES` 的长度**，两边表同构。
#define BOX_BINDER_MAX_INTERFACES 128

typedef struct box_binder_interface {
    char descriptor[BOX_BINDER_MAX_DESCRIPTOR];
    // 不透明令牌，由 binder_java 填（缓存的 jstring）。本文件不解释它，避免让注册表
    // 依赖 jni.h —— 表本身是纯数据。
    void *java_token;
} box_binder_interface_t;

// 登记。descriptor 为 NULL / 空串 / 超长 / 表满 / 重复时分别返回 -1 或已存在的下标。
// 重复登记返回已存在的下标（不重复插入）。
ptrdiff_t box_binder_registry_add(const char *descriptor, void *java_token);

// 查找。未命中返回 NULL。可并发调用。
const box_binder_interface_t *box_binder_registry_find(const char *descriptor);

// 已发布的数量。
size_t box_binder_registry_count(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_BINDER_BINDER_REGISTRY_H
