#include <jni.h>

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_plugin_Entry_nativeHello(JNIEnv *env, jclass) {
    return env->NewStringUTF("Hello World from native code");
}