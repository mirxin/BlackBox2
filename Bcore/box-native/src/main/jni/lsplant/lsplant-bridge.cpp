#include <jni.h>
#include <android/log.h>
#include <lsplant.hpp>

#include "lsplant-unhook-guard.h"

#define LOG_TAG "LSPlantBridge"

// 本文件是 xin.micro.blackbox.lsplant.LSPlantHook 的 JNI 入口。
//
// 注意：lsplant 的 Hook/UnHook/IsHooked 接收的目标是 java.lang.reflect.Executable
// （API < 26 上是 AbstractMethod），Method 和 Constructor 都是它的实例，
// 所以下面几个入口同时服务普通方法和构造方法，不需要额外区分类型，
// 也不需要新增 JNI 符号。构造方法在 lsplant 内部通过 ArtMethod::IsConstructor()
// 识别，生成的 hooker 是 void 实例方法，回调返回值会被丢弃。
//
// UnHook 前后包了一层 lsplant_unhook_guard：v6.4 的 lsplant 在 java-debuggable
// 运行时（opaque JNI id）做 unhook 会 SIGSEGV，细节见 lsplant-unhook-guard.h。

extern "C" {

JNIEXPORT jobject JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1hookMethod(JNIEnv *env,
                                                             jclass clazz,
                                                             jobject target,
                                                             jobject hooker_object,
                                                             jobject callback_method) {
    if (env == nullptr || target == nullptr || hooker_object == nullptr || callback_method == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_hookMethod: invalid arguments");
        return nullptr;
    }

    // target 可以是 Method，也可以是 Constructor
    jobject backup = lsplant::Hook(env, target, hooker_object, callback_method);
    if (backup != nullptr) {
        // 记下 target -> backup，UnHook 时需要靠它把 ART 的编码引回 target。
        lsplant_unhook_guard::Record(env, target, backup);
    }
    return backup;
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1unhookMethod(JNIEnv *env,
                                                               jclass clazz,
                                                               jobject target) {
    if (env == nullptr || target == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_unhookMethod: invalid arguments");
        return false;
    }

    // target 可以是 Method，也可以是 Constructor
    const auto redirect = lsplant_unhook_guard::BeforeUnhook(env, target);
    const bool result = lsplant::UnHook(env, target);
    lsplant_unhook_guard::AfterUnhook(env, redirect, result);
    return result;
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1isHooked(JNIEnv *env,
                                                           jclass clazz,
                                                           jobject target) {
    if (env == nullptr || target == nullptr) {
        return false;
    }

    // target 可以是 Method，也可以是 Constructor
    return lsplant::IsHooked(env, target);
}

}  // extern "C"
