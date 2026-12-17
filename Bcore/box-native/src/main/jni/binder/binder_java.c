#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "binder/binder_java.h"

#include <stdatomic.h>

#include "binder/binder_parcel.h"
#include "log.h"

// Java 侧引用。全部是全局引用，活到进程结束（不释放：拦截一旦装上就一直在用）。
static JavaVM *g_vm = NULL;
static _Atomic(bool) g_ready = false;
static jclass g_interceptor_class = NULL;
static jclass g_parcel_class = NULL;
static jmethodID g_on_transact = NULL;
static jmethodID g_parcel_obtain = NULL;   // static Parcel obtain(long nativePtr)
static jmethodID g_parcel_recycle = NULL;  // void recycle()

static void clear_pending_exception(JNIEnv *env) {
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }
}

// Parcel.obtain(long) 是 @hide 的 protected static。JNI 的 GetStaticMethodID 不看访问
// 修饰符，但非 SDK 接口限制同样覆盖 JNI 查找 —— 那条限制已由 BlackBoxCore 在
// doAttachBaseContext() 里通过 HiddenApiBypass.addHiddenApiExemptions("") 在进程级解除，
// 且早于本函数的调用点。这里只在 attach 阶段查一次，热路径不再碰任何查找。
static bool resolve_parcel_accessors(JNIEnv *env) {
    jclass parcel_class = (*env)->FindClass(env, "android/os/Parcel");
    if (parcel_class == NULL) {
        clear_pending_exception(env);
        LOGE("binder: cannot find android/os/Parcel");
        return false;
    }

    // 只认 obtain(long)：本库只编 arm64（abiFilters = arm64-v8a），而 Parcel(long) 从
    // API 21 起就有，obtain(int) 那条只存在于更老的 32 位实现上，不需要兼容。
    g_parcel_obtain = (*env)->GetStaticMethodID(env, parcel_class, "obtain",
                                                "(J)Landroid/os/Parcel;");
    if (g_parcel_obtain == NULL) {
        clear_pending_exception(env);
        (*env)->DeleteLocalRef(env, parcel_class);
        LOGE("binder: Parcel.obtain(long) is not accessible; "
             "binder interception unavailable");
        return false;
    }

    g_parcel_recycle = (*env)->GetMethodID(env, parcel_class, "recycle", "()V");
    if (g_parcel_recycle == NULL) {
        clear_pending_exception(env);
        (*env)->DeleteLocalRef(env, parcel_class);
        LOGE("binder: Parcel.recycle() is not accessible");
        return false;
    }

    // 必须留 Parcel 类的全局引用：obtain 是 Parcel 自己的静态方法，CallStaticObjectMethod
    // 要求传入的 class 就是声明它的类。拿 interceptor 的 jclass 去调只能撞
    // NoSuchMethodError。
    g_parcel_class = (jclass)(*env)->NewGlobalRef(env, parcel_class);
    (*env)->DeleteLocalRef(env, parcel_class);
    return g_parcel_class != NULL;
}

bool box_binder_java_attach(JNIEnv *env) {
    if (atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return true;
    }
    if (env == NULL) {
        return false;
    }

    // Parcel 访问器是解析事务头的前提，先确认它在。
    if (!box_binder_parcel_resolve()) {
        return false;
    }

    jclass local = (*env)->FindClass(env, BOX_BINDER_INTERCEPTOR_CLASS);
    if (local == NULL) {
        clear_pending_exception(env);
        LOGE("binder: cannot find %s; binder interception unavailable",
             BOX_BINDER_INTERCEPTOR_CLASS);
        return false;
    }

    // (String descriptor, int code, Parcel data, Parcel reply, int argsOffset) -> int
    g_on_transact = (*env)->GetStaticMethodID(
            env, local, "onTransact",
            "(Ljava/lang/String;ILandroid/os/Parcel;Landroid/os/Parcel;I)I");
    if (g_on_transact == NULL) {
        clear_pending_exception(env);
        (*env)->DeleteLocalRef(env, local);
        LOGE("binder: %s.onTransact signature mismatch", BOX_BINDER_INTERCEPTOR_CLASS);
        return false;
    }

    g_interceptor_class = (jclass)(*env)->NewGlobalRef(env, local);
    (*env)->DeleteLocalRef(env, local);
    if (g_interceptor_class == NULL) {
        return false;
    }

    if (!resolve_parcel_accessors(env)) {
        return false;
    }

    if ((*env)->GetJavaVM(env, &g_vm) != JNI_OK || g_vm == NULL) {
        LOGE("binder: GetJavaVM failed");
        return false;
    }

    atomic_store_explicit(&g_ready, true, memory_order_release);
    LOGI("binder: java bridge attached");
    return true;
}

bool box_binder_java_available(void) {
    return atomic_load_explicit(&g_ready, memory_order_acquire);
}

void *box_binder_java_new_token(const char *descriptor) {
    if (!box_binder_java_available() || descriptor == NULL) {
        return NULL;
    }
    JNIEnv *env = NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **) &env, JNI_VERSION_1_6) != JNI_OK || env == NULL) {
        return NULL;
    }

    jstring local = (*env)->NewStringUTF(env, descriptor);
    if (local == NULL) {
        clear_pending_exception(env);
        return NULL;
    }
    jobject global = (*env)->NewGlobalRef(env, local);
    (*env)->DeleteLocalRef(env, local);
    return (void *) global;
}

// 把裸 Parcel 指针包成 Java 侧 Parcel 对象。
//
// obtain(long) 会把 mOwnsNativeParcelObject 置为 false，因此这个对象无论被 recycle()
// 还是被 finalize()，都不会销毁我们的 Parcel；我们在 dispatch 末尾自己 recycle()，
// 让它回到 sHolderPool 复用。
static jobject wrap_parcel(JNIEnv *env, const void *parcel) {
    if (parcel == NULL) {
        return NULL;
    }
    return (*env)->CallStaticObjectMethod(env, g_parcel_class, g_parcel_obtain,
                                          (jlong)(intptr_t) parcel);
}

static void unwrap_parcel(JNIEnv *env, jobject parcel) {
    if (parcel != NULL) {
        (*env)->CallVoidMethod(env, parcel, g_parcel_recycle);
        clear_pending_exception(env);
    }
}

int box_binder_java_dispatch(const box_binder_interface_t *iface, uint32_t code,
                             const void *data, void *reply, size_t args_offset) {
    if (iface == NULL || iface->java_token == NULL || g_on_transact == NULL) {
        return BOX_BINDER_NOT_HANDLED;
    }
    if (!box_binder_java_available()) {
        return BOX_BINDER_NOT_HANDLED;
    }

    // 没有 Java 线程附着时直接放弃：解参数必须回到 Java，而给任意 native 线程做
    // AttachCurrentThread 会在 ART 线程列表上留下长期痕迹，这些线程上的调用本来也没有
    // Java hook 可用。
    JNIEnv *env = NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **) &env, JNI_VERSION_1_6) != JNI_OK || env == NULL) {
        return BOX_BINDER_NOT_HANDLED;
    }

    const size_t saved_position = box_binder_parcel_position(data);

    jobject data_object = wrap_parcel(env, data);
    if (data_object == NULL) {
        clear_pending_exception(env);
        return BOX_BINDER_NOT_HANDLED;
    }

    // oneway 事务的 reply 是 NULL，这是正常情况，不是错误。
    jobject reply_object = NULL;
    if (reply != NULL) {
        reply_object = wrap_parcel(env, reply);
        if (reply_object == NULL) {
            clear_pending_exception(env);
            unwrap_parcel(env, data_object);
            (*env)->DeleteLocalRef(env, data_object);
            return BOX_BINDER_NOT_HANDLED;
        }
    }

    const jint handled = (*env)->CallStaticIntMethod(
            env, g_interceptor_class, g_on_transact, (jstring) iface->java_token, (jint) code,
            data_object, reply_object, (jint) args_offset);

    // Java 侧吞掉自己能处理的所有异常；能逃出来的只有「hook 代码写错」这类 bug。
    const bool raised = (*env)->ExceptionCheck(env) != 0;
    if (raised) {
        clear_pending_exception(env);
        LOGW("binder: %s(code=%u) threw from Java; falling back to the real transaction",
             iface->descriptor, code);
    }

    unwrap_parcel(env, reply_object);
    unwrap_parcel(env, data_object);
    // 这两个是本地引用：native 线程（AttachCurrentThread 后长期存活）没有 Java 方法栈帧，
    // 不主动删会在该线程的 local ref 表里一直累积（也把已 recycle 的 Parcel 对象钉住）。
    if (reply_object != NULL) {
        (*env)->DeleteLocalRef(env, reply_object);
    }
    (*env)->DeleteLocalRef(env, data_object);

    if (!raised && handled == BOX_BINDER_HANDLED) {
        // 本地完成的事务绕过了 waitForResponse()，因此必须自己补上真实现会做的
        // 「把调用方指针复位」：
        //   - reply：真实路径在 ipcSetDataReference() 里 initState() 把 mDataPos 置 0；
        //     不置 0 的话 Java 侧 _reply.readException() / readTypedObject() 从写入末尾
        //     开始读，本地返回的每一个结果都会被读成 null / 0。
        //   - data：真实路径不改变调用方 data 的位置；这里解码时挪过它，要还原回
        //     进入时的位置，与直通路径保持一致。
        if (reply != NULL) {
            box_binder_parcel_set_position(reply, 0);
        }
        box_binder_parcel_set_position(data, saved_position);
        return BOX_BINDER_HANDLED;
    }

    // 未认领 / Java 抛了异常：把读写位置还原，转发出去的必须是与进来时完全一致的事务。
    box_binder_parcel_set_position(data, saved_position);
    return BOX_BINDER_NOT_HANDLED;
}
