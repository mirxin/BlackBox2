/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "binder/binder_java.h"

#include <pthread.h>
#include <stdatomic.h>

#include "binder/binder_parcel.h"
#include "log.h"

static JavaVM *g_vm = NULL;
static _Atomic(bool) g_ready = false;
static jclass g_interceptor_class = NULL;
static jclass g_parcel_class = NULL;
static jmethodID g_on_transact = NULL;
static jmethodID g_parcel_obtain = NULL;
static jmethodID g_parcel_recycle = NULL;
static pthread_mutex_t g_attach_mutex = PTHREAD_MUTEX_INITIALIZER;

static void clear_pending_exception(JNIEnv *env) {
    if (env != NULL && (*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
    }
}

static bool resolve_parcel_accessors(JNIEnv *env) {
    jclass parcel_class = (*env)->FindClass(env, "android/os/Parcel");
    if (parcel_class == NULL) {
        clear_pending_exception(env);
        LOGE("binder: cannot find android/os/Parcel");
        return false;
    }

    jmethodID obtain = (*env)->GetStaticMethodID(env, parcel_class, "obtain",
                                                 "(J)Landroid/os/Parcel;");
    if (obtain == NULL) {
        clear_pending_exception(env);
        (*env)->DeleteLocalRef(env, parcel_class);
        LOGE("binder: Parcel.obtain(long) is not accessible");
        return false;
    }

    jmethodID recycle = (*env)->GetMethodID(env, parcel_class, "recycle", "()V");
    if (recycle == NULL) {
        clear_pending_exception(env);
        (*env)->DeleteLocalRef(env, parcel_class);
        LOGE("binder: Parcel.recycle() is not accessible");
        return false;
    }

    jclass global = (jclass)(*env)->NewGlobalRef(env, parcel_class);
    (*env)->DeleteLocalRef(env, parcel_class);
    if (global == NULL) {
        clear_pending_exception(env);
        LOGE("binder: cannot hold a global reference to android/os/Parcel");
        return false;
    }
    g_parcel_obtain = obtain;
    g_parcel_recycle = recycle;
    g_parcel_class = global;
    return true;
}

bool box_binder_java_attach(JNIEnv *env) {
    if (atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return true;
    }
    if (env == NULL) {
        return false;
    }

    bool attached = false;
    jclass local = NULL;
    jmethodID on_transact = NULL;
    jclass interceptor = NULL;
    JavaVM *vm = NULL;

    pthread_mutex_lock(&g_attach_mutex);
    if (atomic_load_explicit(&g_ready, memory_order_acquire)) {
        attached = true;
        goto done;
    }

    if (!box_binder_parcel_resolve()) {
        goto done;
    }

    local = (*env)->FindClass(env, BOX_BINDER_INTERCEPTOR_CLASS);
    if (local == NULL) {
        clear_pending_exception(env);
        LOGE("binder: cannot find %s", BOX_BINDER_INTERCEPTOR_CLASS);
        goto done;
    }

    on_transact = (*env)->GetStaticMethodID(
            env, local, "onTransact",
            "(Ljava/lang/String;ILandroid/os/Parcel;Landroid/os/Parcel;I)I");
    if (on_transact == NULL) {
        clear_pending_exception(env);
        (*env)->DeleteLocalRef(env, local);
        LOGE("binder: %s.onTransact signature mismatch", BOX_BINDER_INTERCEPTOR_CLASS);
        goto done;
    }

    interceptor = (jclass)(*env)->NewGlobalRef(env, local);
    (*env)->DeleteLocalRef(env, local);
    local = NULL;
    if (interceptor == NULL) {
        clear_pending_exception(env);
        LOGE("binder: cannot hold a global reference to %s", BOX_BINDER_INTERCEPTOR_CLASS);
        goto done;
    }

    if (!resolve_parcel_accessors(env)) {
        (*env)->DeleteGlobalRef(env, interceptor);
        goto done;
    }

    if ((*env)->GetJavaVM(env, &vm) != JNI_OK || vm == NULL) {
        LOGE("binder: GetJavaVM failed");
        (*env)->DeleteGlobalRef(env, interceptor);
        if (g_parcel_class != NULL) {
            (*env)->DeleteGlobalRef(env, g_parcel_class);
            g_parcel_class = NULL;
        }
        g_parcel_obtain = NULL;
        g_parcel_recycle = NULL;
        goto done;
    }

    g_interceptor_class = interceptor;
    g_on_transact = on_transact;
    g_vm = vm;
    atomic_store_explicit(&g_ready, true, memory_order_release);
    attached = true;

done:
    pthread_mutex_unlock(&g_attach_mutex);
    return attached;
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
    if (global == NULL) {
        clear_pending_exception(env);
        return NULL;
    }
    return (void *) global;
}

void box_binder_java_release_token(void *token) {
    if (token == NULL || !box_binder_java_available()) {
        return;
    }
    JNIEnv *env = NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **) &env, JNI_VERSION_1_6) != JNI_OK || env == NULL) {
        return;
    }
    (*env)->DeleteGlobalRef(env, (jobject) token);
    clear_pending_exception(env);
}

static jobject wrap_parcel(JNIEnv *env, const void *parcel) {
    if (parcel == NULL) {
        return NULL;
    }
    return (*env)->CallStaticObjectMethod(env, g_parcel_class, g_parcel_obtain,
                                          (jlong)(intptr_t) parcel);
}

static void recycle_parcel(JNIEnv *env, jobject parcel) {
    if (parcel != NULL) {
        (*env)->CallVoidMethod(env, parcel, g_parcel_recycle);
        clear_pending_exception(env);
    }
}

int box_binder_java_dispatch(const box_binder_interface_t *iface, uint32_t code,
                             const void *data, void *reply, size_t args_offset) {
    if (!box_binder_java_available()) {
        return BOX_BINDER_NOT_HANDLED;
    }
    if (iface == NULL || iface->java_token == NULL || g_on_transact == NULL) {
        return BOX_BINDER_NOT_HANDLED;
    }
    if (code > (uint32_t) INT32_MAX || args_offset > (size_t) INT32_MAX) {
        return BOX_BINDER_NOT_HANDLED;
    }

    JNIEnv *env = NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **) &env, JNI_VERSION_1_6) != JNI_OK || env == NULL) {
        return BOX_BINDER_NOT_HANDLED;
    }

    const size_t saved_data_position = box_binder_parcel_position(data);
    const size_t saved_reply_position = reply != NULL ? box_binder_parcel_position(reply) : 0;

    jobject data_object = wrap_parcel(env, data);
    if (data_object == NULL) {
        clear_pending_exception(env);
        return BOX_BINDER_NOT_HANDLED;
    }

    jobject reply_object = NULL;
    if (reply != NULL) {
        reply_object = wrap_parcel(env, reply);
        if (reply_object == NULL) {
            clear_pending_exception(env);
            recycle_parcel(env, data_object);
            (*env)->DeleteLocalRef(env, data_object);
            return BOX_BINDER_NOT_HANDLED;
        }
    }

    const jint handled = (*env)->CallStaticIntMethod(
            env, g_interceptor_class, g_on_transact, (jstring) iface->java_token, (jint) code,
            data_object, reply_object, (jint) args_offset);

    const bool raised = (*env)->ExceptionCheck(env) != 0;
    if (raised) {
        clear_pending_exception(env);
        LOGW("binder: %s(code=%u) threw from Java; falling back to the real transaction",
             iface->descriptor, code);
    }

    recycle_parcel(env, reply_object);
    recycle_parcel(env, data_object);
    if (reply_object != NULL) {
        (*env)->DeleteLocalRef(env, reply_object);
    }
    (*env)->DeleteLocalRef(env, data_object);

    if (!raised && handled == BOX_BINDER_HANDLED) {
        if (reply != NULL) {
            box_binder_parcel_set_position(reply, 0);
        }
        box_binder_parcel_set_position(data, saved_data_position);
        return BOX_BINDER_HANDLED;
    }

    box_binder_parcel_set_position(data, saved_data_position);
    if (reply != NULL) {
        box_binder_parcel_set_position(reply, saved_reply_position);
    }
    return BOX_BINDER_NOT_HANDLED;
}
