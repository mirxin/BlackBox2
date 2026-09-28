#include <jni.h>
#include <android/log.h>
#include <lsplant.hpp>

#define LOG_TAG "LSPlantBridge"

extern "C" {

JNIEXPORT jobject JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_nativeHookMethod(JNIEnv *env,
                                                            jclass clazz,
                                                            jobject target_method,
                                                            jobject hooker_object,
                                                            jobject callback_method) {
    if (env == nullptr || target_method == nullptr || hooker_object == nullptr || callback_method == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "nativeHookMethod: invalid arguments");
        return nullptr;
    }

    return lsplant::Hook(env, target_method, hooker_object, callback_method);
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_nativeUnhookMethod(JNIEnv *env,
                                                              jclass clazz,
                                                              jobject target_method) {
    if (env == nullptr || target_method == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "nativeUnhookMethod: invalid arguments");
        return false;
    }

    return lsplant::UnHook(env, target_method);
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_nativeIsHooked(JNIEnv *env,
                                                            jclass clazz,
                                                            jobject target_method) {
    if (env == nullptr || target_method == nullptr) {
        return false;
    }

    return lsplant::IsHooked(env, target_method);
}

}  // extern "C"
