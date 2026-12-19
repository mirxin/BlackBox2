// LSPlant JNI bridge: translates the C ABI in lsplant-bridge.h to lsplant::*.
#include <jni.h>

#include <android/log.h>

#include <dobby.h>
#include <lsplant.hpp>

#include <mutex>

#include "lsplant-bridge.h"

#define LOG_TAG "LSPlantBridge"

namespace {
std::recursive_mutex &BridgeMutex()
{
    static std::recursive_mutex mutex;
    return mutex;
}
}  // namespace

extern "C" {

JNIEXPORT jobject JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1hookMethod(JNIEnv *env, jclass clazz,
                                                              jobject target,
                                                              jobject hooker_object,
                                                              jobject callback_method)
{
    (void)clazz;
    if (env == nullptr || target == nullptr || hooker_object == nullptr ||
        callback_method == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_hookMethod: invalid arguments");
        return nullptr;
    }

    const std::lock_guard<std::recursive_mutex> lock(BridgeMutex());
    try {
        jobject backup = lsplant::Hook(env, target, hooker_object, callback_method);
        if (backup != nullptr) {
            box_lsplant_unhook_guard_record(env, target, backup);
        }
        return backup;
    } catch (...) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_hookMethod: exception");
        return nullptr;
    }
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1unhookMethod(JNIEnv *env, jclass clazz,
                                                                jobject target)
{
    (void)clazz;
    if (env == nullptr || target == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_unhookMethod: invalid arguments");
        return false;
    }

    const std::lock_guard<std::recursive_mutex> lock(BridgeMutex());
    box_lsplant_unhook_redirect_t redirect = {};
    try {
        redirect = box_lsplant_unhook_guard_before_unhook(env, target);
        const bool result = lsplant::UnHook(env, target);
        box_lsplant_unhook_guard_after_unhook(env, &redirect, result);
        return result;
    } catch (...) {
        box_lsplant_unhook_guard_after_unhook(env, &redirect, false);
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_unhookMethod: exception");
        return false;
    }
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1isHooked(JNIEnv *env, jclass clazz,
                                                            jobject target)
{
    (void)clazz;
    if (env == nullptr || target == nullptr) return false;
    try {
        return lsplant::IsHooked(env, target);
    } catch (...) {
        return false;
    }
}

static void *DobbyInlineHook(void *target, void *replacement)
{
    void *backup = nullptr;
    if (DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(replacement),
                  reinterpret_cast<dobby_dummy_func_t *>(&backup)) != RT_SUCCESS) {
        return nullptr;
    }
    return backup;
}

static bool DobbyInlineUnhook(void *target)
{
    return DobbyDestroy(target) == RT_SUCCESS;
}

bool InitLsplant(JNIEnv *env)
{
    return box_lsplant_init(env, DobbyInlineHook, DobbyInlineUnhook, "MyGeneratedClass",
                            "Dobby");
}

}  // extern "C"
