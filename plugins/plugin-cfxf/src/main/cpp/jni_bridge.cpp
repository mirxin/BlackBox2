#include "snapshot_text.h"

#include <jni.h>

#include <android/log.h>

#define LOG_TAG "CfxfNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_cfxf_NativeBridge_native_1capture(JNIEnv* env, jclass, jint maxBodies) {
    char* text = cfxf::bridge::CaptureText(maxBodies);
    if (text == nullptr) {
        LOGE("capture failed: out of memory");
        return env->NewStringUTF("capture failed: out of memory");
    }
    jstring result = env->NewStringUTF(text);
    cfxf::bridge::FreeText(text);
    return result;
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_cfxf_NativeBridge_native_1version(JNIEnv* env, jclass) {
    return env->NewStringUTF("cfxf-collision 1");
}
