#include <jni.h>
#include <dobby.h>

#include <mutex>

extern "C" __attribute__((noinline)) const char *plugin_greeting() {
    return "Hello World from native code";
}

static const char *hooked_greeting() {
    return "Hello World through Dobby";
}

static std::once_flag hook_once;

static void install_greeting_hook() {
    std::call_once(hook_once, [] {
        DobbyHook(reinterpret_cast<void *>(plugin_greeting),
                  reinterpret_cast<dobby_dummy_func_t>(hooked_greeting), nullptr);
    });
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_example_plugin_Entry_nativeHello(JNIEnv *env, jclass) {
    install_greeting_hook();
    return env->NewStringUTF(plugin_greeting());
}
