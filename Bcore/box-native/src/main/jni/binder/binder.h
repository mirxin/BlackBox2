#ifndef BOX_BINDER_BINDER_H
#define BOX_BINDER_BINDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// binder 层：在 native 侧拦截框架 AIDL 调用，取代 Java 层的 java.lang.reflect.Proxy。
//
// 为什么要有这一层（稳定性是唯一动机）：
//
//   现有 BinderInvocationStub 用 java.lang.reflect.Proxy 造一个「假的 IInterface」塞回
//   ServiceManager 的缓存，靠 queryLocalInterface() 让 asInterface() 返回它。只要有一段
//   native 代码（系统库、厂商 so、framework 里的 JNI）通过 JNI 拿到这个对象再回调，就会
//   踩到 reflect.Proxy 的 dex_method_index 与 GetDexCache() 属于不同 dex 的错位，
//   CheckJNI 直接 abort：
//
//     JNI DETECTED ERROR: the return type of CallIntMethodV does not match ...
//
//   本层把拦截点挪到 libbinder 的 IPCThreadState::transact —— 那是**每一笔**框架调用
//   的必经之路，在 BpBinder::transact 之下、writeTransactionData 之上，一次拦截同时覆盖
//   同步与 oneway。被拦下的调用在本进程内就地完成（解参数 → 跑 Java hook → 写 reply），
//   不需要回答「谁是真正的 IInterface」，因此**完全不需要 reflect.Proxy**，也不必改动
//   ServiceManager 的任何字段，对 native 调用方天然安全。
//
// 代价（必须知道，也决定了本层的能力边界）：
//
//   1. 解码参数要靠 Java 侧的 AIDL 编解码器，所以只能处理**已经 attach 到 ART 的线程**
//      发起的调用；纯 native 线程（没 attach）一律直通。
//   2. 只能实现「截断型」hook（直接给出返回值）。「先调真实服务再改写结果」的 afterHook
//      语义在这个位置拿不到目标 binder，且 reply 里可能带 binder 对象（无法 marshal），
//      因此不提供 —— 需要那种语义的接口继续留在 BinderInvocationStubX 上。
//
// 未注册的描述符不会被识别，热路径只剩「解事务头 + 一次 strcmp 循环」，直通不额外分配。

// 统计。全部是单调计数器，读取无锁。
typedef struct box_binder_stats {
    uint64_t transacts;      // replacement 被调用的总次数（含未注册描述符）
    uint64_t parsed;         // 成功解析出 AIDL 事务头的次数
    uint64_t matched;        // 描述符命中注册表的次数
    uint64_t intercepted;    // 真正被本层接管（未转发给真实 binder）的次数
} box_binder_stats_t;

// 安装拦截。幂等。
//
// 失败只 LOGE 并返回 false，调用方不要因此中断 Java 侧的初始化 —— 拦截装不上的进程
// 只是「这一套 hook 不生效」，原有的 BinderInvocationStub 路径仍然照常工作。
bool box_binder_install(void);

// 是否已安装成功（replacement 的 trampoline 已发布）。
bool box_binder_installed(void);

// 登记一个要被拦截的接口描述符（AIDL 的 DESCRIPTOR，例如
// "android.os.IDeviceIdentifiersPolicyService"）。重复登记返回 true。
//
// 必须先 attach Java 侧（box_binder_java_attach），否则返回 false：登记项要携带一个
// 缓存的 jstring，热路径上不能再为它分配。
bool box_binder_register_interface(const char *descriptor);

// 已登记的描述符数量。
size_t box_binder_interface_count(void);

// 取统计快照。out 可为 NULL。
void box_binder_get_stats(box_binder_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif  // BOX_BINDER_BINDER_H
