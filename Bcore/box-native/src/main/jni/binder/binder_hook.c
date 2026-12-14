#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "binder/binder_hook.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdint.h>

#include "binder/binder_java.h"
#include "binder/binder_parcel.h"
#include "binder/binder_registry.h"
#include "common/xdl-bridge.h"
#include "hook/hook.h"
#include "log.h"

// 拦截点：android::IPCThreadState::transact(int32_t, uint32_t, const Parcel&, Parcel*, uint32_t)
//
// 为什么是它（而不是 BpBinder::transact，也不是 Java 的 BinderProxy.transact）：
//
//   - 它在 BpBinder::transact 之下、writeTransactionData 之上，data / reply 都是完整的
//     Parcel，一次拦截同时覆盖同步与 oneway（oneway 只是 flags 里带 TF_ONE_WAY）。
//   - 它跑在本进程内，被拦下的调用可以就地完成，不需要「谁是真正的 IBinder」这个答案
//     —— 这正是能彻底摆脱 java.lang.reflect.Proxy 的原因。
//   - 它是 C++ 导出符号，在 libbinder 的 version script 里，xDL 拿得到。
//
// 符号名带 Itanium ABI 修饰，改名即失效。它是 libbinder 的稳定导出 ABI：从 Android 8
// 到 16 的 libbinder.arm64.map 逐版本核对过，签名与修饰名都没变。
#define BOX_BINDER_TRANSACT_SYMBOL \
    "_ZN7android14IPCThreadState8transactEijRKNS_6ParcelEPS1_j"

// status_t 是 int32_t。
#define BOX_BINDER_NO_ERROR 0

// 原函数原型。C++ 成员函数的 this 在 arm64 上就是第一个参数，按普通 C 调用约定转发。
typedef int32_t (*box_binder_transact_fn)(void *self, int32_t handle, uint32_t code,
                                          const void *data, void *reply, uint32_t flags);

static box_hook_slot_t g_transact = BOX_HOOK_SLOT_INIT;
static box_hook_once_t g_install_once = BOX_HOOK_ONCE_INIT;

static _Atomic(uint64_t) g_transacts = 0;
static _Atomic(uint64_t) g_parsed = 0;
static _Atomic(uint64_t) g_matched = 0;
static _Atomic(uint64_t) g_intercepted = 0;

// 同接口重入闸门。
//
// Java 侧的 hook 有可能为了拿「真实值」再通过 ServiceManager 取同一个服务、调同名方法。
// 那个调用会重新走到本 replacement，若再拦一次就是无限递归。用一条**每线程**的活动
// 描述符栈记下正在处理的接口，命中同一描述符就直接转发。
//
// 深度上限 8：AIDL 事务的实际嵌套深度在 2 层以内，8 已远超需要；一旦超过就一律转发，
// 宁可少拦一个 hook，也不能在 binder 线程上把栈打穿。
#define BOX_BINDER_MAX_DEPTH 8
static _Thread_local const char *g_active[BOX_BINDER_MAX_DEPTH];
static _Thread_local size_t g_active_depth = 0;

static bool is_active(const char *descriptor) {
    for (size_t i = 0; i < g_active_depth; ++i) {
        if (g_active[i] == descriptor) {
            return true;
        }
    }
    return false;
}

static void push_active(const char *descriptor) {
    if (g_active_depth < BOX_BINDER_MAX_DEPTH) {
        g_active[g_active_depth++] = descriptor;
    }
}

static void pop_active(void) {
    if (g_active_depth > 0) {
        --g_active_depth;
    }
}

// 原样直通。
//
// 槽里没就位时返回 UNKNOWN_TRANSACTION 而不是调空指针：安装过程中别的线程可能已经在跑
// 新入口，而 trampoline 尚未发布。UNKNOWN_TRANSACTION 会让 BpBinder::transact 按
// 「对端不认识这个事务」正常返回，不会崩。
static int32_t forward(void *self, int32_t handle, uint32_t code, const void *data,
                       void *reply, uint32_t flags) {
    box_binder_transact_fn original = (box_binder_transact_fn) box_hook_slot_get(&g_transact);
    if (original == NULL) {
        return -EBADMSG;
    }
    return original(self, handle, code, data, reply, flags);
}

static int32_t hooked_transact(void *self, int32_t handle, uint32_t code, const void *data,
                               void *reply, uint32_t flags) {
    atomic_fetch_add_explicit(&g_transacts, 1, memory_order_relaxed);

    // 热路径第一判：没 attach Java 就没必要解事务头。
    if (!box_binder_java_available()) {
        return forward(self, handle, code, data, reply, flags);
    }

    // 空 Parcel 直通。BpBinder::getInterfaceDescriptor() 的 INTERFACE_TRANSACTION 就是
    // 这种：data() 为 NULL。没有这条分支，第一次解引用就段错误。
    const uint8_t *bytes = box_binder_parcel_data(data);
    const size_t size = box_binder_parcel_size(data);
    if (bytes == NULL || size == 0) {
        return forward(self, handle, code, data, reply, flags);
    }

    box_binder_transaction_header_t header;
    if (!box_binder_parse_header(bytes, size, &header)) {
        // RPC / 手写 Parcel / 对端是别的 libbinder 版本：不认，直通。
        return forward(self, handle, code, data, reply, flags);
    }
    atomic_fetch_add_explicit(&g_parsed, 1, memory_order_relaxed);

    const box_binder_interface_t *iface = box_binder_registry_find(header.descriptor);
    if (iface == NULL) {
        return forward(self, handle, code, data, reply, flags);
    }
    atomic_fetch_add_explicit(&g_matched, 1, memory_order_relaxed);

    if (g_active_depth >= BOX_BINDER_MAX_DEPTH || is_active(iface->descriptor)) {
        // 同接口重入：转给真实服务，让「先取真实值再加工」的 hook 能正常工作。
        return forward(self, handle, code, data, reply, flags);
    }

    push_active(iface->descriptor);
    const int handled = box_binder_java_dispatch(iface, code, data, reply, header.args_offset);
    pop_active();

    if (handled != BOX_BINDER_HANDLED) {
        return forward(self, handle, code, data, reply, flags);
    }

    atomic_fetch_add_explicit(&g_intercepted, 1, memory_order_relaxed);
    // 本地已完成：没走驱动，也就不会有 BR_REPLY 在等我们收。reply 已由 Java 侧写好
    // （writeNoException + 结果），直接报成功，语义与正常往返完全一致。
    return BOX_BINDER_NO_ERROR;
}

bool box_binder_hook_ready(void) {
    return box_hook_slot_available(&g_transact);
}

bool box_binder_hook_install(void) {
    if (!box_hook_once_begin(&g_install_once)) {
        // 另一个线程正在装，或已经装过。以槽是否就位为准。
        return box_binder_hook_ready();
    }

    bool installed = false;

    if (!box_binder_parcel_resolve()) {
        goto done;
    }

    // libbinder.so 由 Zygote 起就载入，按已加载表查即可（XDL_DEFAULT 不会触发 dlopen）。
    void *handle = box_xdl_open("libbinder.so", XDL_DEFAULT);
    if (handle == NULL) {
        LOGW("binder: libbinder.so is not loaded; interception stays disabled");
        goto done;
    }
    void *target = box_xdl_sym_export(handle, BOX_BINDER_TRANSACT_SYMBOL, NULL);
    if (target == NULL) {
        LOGE("binder: %s not exported by libbinder.so; interception stays disabled",
             BOX_BINDER_TRANSACT_SYMBOL);
        goto done;
    }

    // force_inline：必须进程级生效。transact 的调用点遍布 libbinder 自己以及每个直接
    // 持有 IPCThreadState 的库，PLT 腿只改「调用者自己的」GOT 槽，覆盖不到。
    const box_hook_install_t request = {
            .symbol = BOX_BINDER_TRANSACT_SYMBOL,
            .callee = "libbinder.so",
            .target = target,
            .replacement = (dobby_dummy_func_t) &hooked_transact,
            .publish = &box_hook_publish_to_slot,
            .context = &g_transact,
            /*force_inline=*/ .force_inline = true,
    };
    if (!box_hook_install_request(&request)) {
        LOGE("binder: failed to hook IPCThreadState::transact; interception stays disabled");
        goto done;
    }
    if (!box_hook_slot_available(&g_transact)) {
        // 入口已改写但原始实现没发布：转发侧会拿到空 trampoline。这种状态不能算成功。
        LOGE("binder: transact hooked but the original was not published");
        goto done;
    }

    installed = true;
    LOGI("binder: hooked IPCThreadState::transact at %p", target);

done:
    box_hook_once_finish(&g_install_once);
    return installed;
}

void box_binder_stats_snapshot(uint64_t *transacts, uint64_t *parsed, uint64_t *matched,
                               uint64_t *intercepted) {
    if (transacts != NULL) {
        *transacts = atomic_load_explicit(&g_transacts, memory_order_relaxed);
    }
    if (parsed != NULL) {
        *parsed = atomic_load_explicit(&g_parsed, memory_order_relaxed);
    }
    if (matched != NULL) {
        *matched = atomic_load_explicit(&g_matched, memory_order_relaxed);
    }
    if (intercepted != NULL) {
        *intercepted = atomic_load_explicit(&g_intercepted, memory_order_relaxed);
    }
}
