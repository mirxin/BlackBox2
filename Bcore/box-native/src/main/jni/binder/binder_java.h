#ifndef BOX_BINDER_BINDER_JAVA_H
#define BOX_BINDER_BINDER_JAVA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <jni.h>

#include "binder/binder_registry.h"

#ifdef __cplusplus
extern "C" {
#endif

// binder 层与 Java 侧的桥。
//
// 分工：**native 决定「是否值得交给 Java」**（事务头能解析 + 描述符已登记），
// **Java 决定「这条 code 要做什么」**（参数解码、跑 hook、写回复）。
// native 因此不认识任何具体接口，新增一个被拦的服务只需在 Java 侧登记。

// Java 侧被调用的类，必须与 NativeBinderInterceptor 的包名逐字一致。
//
// 它放在 box-client 而不是 box-native：拦截要做 AIDL 编解码，而编解码器在 box-client，
// 放在 box-native 会形成反向依赖。native 只在 attach 时按名字 FindClass 一次。
#define BOX_BINDER_INTERCEPTOR_CLASS \
    "xin/micro/blackbox/client/hook/NativeBinderInterceptor"

// dispatch 的返回约定。
#define BOX_BINDER_NOT_HANDLED 0  // 交给原始 transact（Java 没认领这条事务）
#define BOX_BINDER_HANDLED 1      // 已在本地处理完，reply 已写好

// 初始化 Java 侧引用。幂等。必须从 Java 线程调（FindClass 才拿得到应用 ClassLoader）。
bool box_binder_java_attach(JNIEnv *env);

// 是否已成功 attach。热路径上是一次原子读。
bool box_binder_java_available(void);

// 为一个已登记的描述符造 Java 侧令牌（缓存的 jstring 全局引用）。失败返回 NULL。
//
// 令牌是给热路径用的：每笔事务都 new 一个 jstring 会在 GC 上留下可见开销，而描述符
// 集合在进程生命周期内固定。
void *box_binder_java_new_token(const char *descriptor);

// 把一条已识别的事务交给 Java。
//
// data / reply 是 libbinder 的真实 Parcel 指针，Java 侧拿到的是**指向同一份原生内存**的
// Parcel 对象（Parcel.obtain(long)），所以 readStrongBinder / writeStrongBinder 都正常。
// 换成「复制字节再 unmarshall」会在带 binder 参数的事务上直接失效 —— unmarshall 不重建
// object 表，读出来的 binder 是 null。
//
// args_offset 是第一个参数在 data 里的偏移（已跳过信封与描述符）。
//
// 返回 BOX_BINDER_HANDLED 表示事务已在本地完成；否则调用方必须原样转发，此时 data 的
// 读写位置已被恢复成进入时的值。
int box_binder_java_dispatch(const box_binder_interface_t *iface, uint32_t code,
                             const void *data, void *reply, size_t args_offset);

#ifdef __cplusplus
}
#endif

#endif  // BOX_BINDER_BINDER_JAVA_H
