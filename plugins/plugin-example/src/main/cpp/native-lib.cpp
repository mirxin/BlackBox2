#include <jni.h>
#include <android/log.h>

#define LOG_TAG "ExampleNative"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)

// 插件模板的 native 部分：只证明 so 被正确加载、JNI 能正常回调。
// 真正需要 hook 时把 Dobby 接进来（见 build.gradle 的 CMake 开关与 plugin-kirito 的实现）。

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_plugin_NativeBridge_native_1hello(JNIEnv *env, jclass) {
    LOGI("native_hello called");
    return env->NewStringUTF("Hello World from native code");
}
