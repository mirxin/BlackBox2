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
#include <jni.h>

#include <android/log.h>
#include <stdbool.h>
#include <stdint.h>

#include "binder/binder.h"
#include "binder/binder_java.h"
#include "exec/exec.h"
#include "hide/hide.h"
#include "io/io.h"
#include "link/link.h"
#include "lsplant/lsplant-bridge.h"
#include "preload.h"

#define LOG_TAG "VMCoreJNI"

// JNI export names must stay byte-identical to VMCore.java native_* declarations.
JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    if (vm == NULL) {
        return JNI_EVERSION;
    }
    JNIEnv *env = NULL;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        return JNI_EVERSION;
    }
    if (env == NULL) {
        return JNI_EVERSION;
    }

    if (!InitLsplant(env)) {
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
        }
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "LSPlant initialization failed; continuing without it");
    }
    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initPreload(JNIEnv *env, jclass clazz) {
    (void)env;
    (void)clazz;
    (void)box_preload_run();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initIoRedirect(JNIEnv *env, jclass clazz) {
    (void)env;
    (void)clazz;
    box_io_init_file_redirect_hooks();
    box_exec_preload_init();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1fakeBuild(JNIEnv *env, jclass clazz) {
    (void)clazz;
    if (env != NULL && !box_hide_apply_fake_build(env)) {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "fakeBuild: some Build fields were not applied");
    }
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1setVpid(JNIEnv *env, jclass clazz, jint vpid) {
    (void)env;
    (void)clazz;
    if (!box_link_set_vpid((int32_t)vpid, /*wait_for_config=*/true)) {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "setVpid: link registration failed (vpid=%d)", (int)vpid);
    }
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initBinderInterceptor(JNIEnv *env, jclass clazz) {
    (void)clazz;
    if (env == NULL || !box_binder_java_attach(env)) {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "initBinderInterceptor: java bridge attach failed");
        return JNI_FALSE;
    }
    if (!box_binder_install()) {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "initBinderInterceptor: hook installation failed");
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1registerBinderInterface(JNIEnv *env, jclass clazz,
                                                                      jstring descriptor) {
    (void)clazz;
    if (env == NULL || descriptor == NULL) {
        return JNI_FALSE;
    }

    const char *chars = (*env)->GetStringUTFChars(env, descriptor, NULL);
    if (chars == NULL) {
        return JNI_FALSE;
    }

    const bool registered = box_binder_register_interface(chars);
    (*env)->ReleaseStringUTFChars(env, descriptor, chars);
    return registered ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jlongArray JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1binderStats(JNIEnv *env, jclass clazz) {
    (void)clazz;
    if (env == NULL || !box_binder_installed()) {
        return NULL;
    }

    box_binder_stats_t stats;
    box_binder_get_stats(&stats);

    jlongArray array = (*env)->NewLongArray(env, 4);
    if (array == NULL) {
        return NULL;
    }
    const jlong values[4] = {
            (jlong) stats.transacts,
            (jlong) stats.parsed,
            (jlong) stats.matched,
            (jlong) stats.intercepted,
    };
    (*env)->SetLongArrayRegion(env, array, 0, 4, values);
    return array;
}
