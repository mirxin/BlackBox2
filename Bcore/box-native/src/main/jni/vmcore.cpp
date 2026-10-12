#include <jni.h>
#include <android/log.h>
#include <cstdlib>
#include <cstring>
#include <string>

#include "hide/fake_build.h"
#include "io/io_hook.h"
#include "io/redirect.h"
#include "preload.h"
#include "syscall/mprotect-hook.h"

extern "C" bool InitLsplant(JNIEnv *env);

#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"
#define LOG_TAG "VMCoreJNI"

struct
{
    JavaVM *vm;
    jclass VMCoreClass;
} VMCore;

JNIEnv *getEnv()
{
    JNIEnv *env;
    VMCore.vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6);
    return env;
}

JNIEnv *ensureEnvCreated()
{
    JNIEnv *env = getEnv();
    if (env == NULL)
    {
        VMCore.vm->AttachCurrentThread(&env, NULL);
    }
    return env;
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved)
{
    JNIEnv *env;
    VMCore.vm = vm;
    if (vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK)
    {
        return JNI_EVERSION;
    }

    if (!InitLsplant(env))
    {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "LSPlant initialization failed; continuing without it");
    }

    // registerMethod(env);
    return JNI_VERSION_1_6;
}

//============ JNI Method ==============

#ifdef __cplusplus
extern "C" {
#endif

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_initPreload(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::preload::run();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_initIORedirect(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::io::init_file_redirect_hooks();
}

// 覆写 android.os.Build 的静态字段（BRAND / MODEL / DEVICE ...）。
// 在 guest 进程 Java 侧调用，必须在 ART 已启动后、业务读取 Build 字段之前执行。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_fakeBuild(JNIEnv *env, jclass clazz)
{
    if (!box::hide::apply_fake_build(env))
    {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "fakeBuild: some Build fields were not applied");
    }
}


JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setUserId(JNIEnv *env, jclass clazz, jint userId)
{
    // 配置由 io 模块加锁保护，避免 hook 线程读到写了一半的 std::string。
    box::io::set_redirect_user_id(userId);
}

// /storage/emulated/*/Android/data/xin.micro.blackbox/virtual/
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setInternalDirectoryPrefix(JNIEnv *env, jclass clazz, jstring prefix)
{
    if (prefix == nullptr) {
        return;
    }

    const char *prefixChars = env->GetStringUTFChars(prefix, nullptr);
    if (prefixChars == nullptr) {
        return; // 内存不足
    }

    box::io::set_internal_directory_prefix(prefixChars);

    // 用完必须释放！
    env->ReleaseStringUTFChars(prefix, prefixChars);
}

// /data/data/xin.micro.blackbox/virtual/
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setExternalDirectoryPrefix(JNIEnv *env, jclass clazz, jstring prefix)
{
    if (prefix == nullptr) {
        return;
    }

    const char *prefixChars = env->GetStringUTFChars(prefix, nullptr);
    if (prefixChars == nullptr) {
        return; // 内存不足
    }

    box::io::set_external_directory_prefix(prefixChars);

    // 用完必须释放！
    env->ReleaseStringUTFChars(prefix, prefixChars);
}

// 宿主包名：宿主自身的私有目录不能被重定向进虚拟根（见 io/redirect.h）。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setHostPackageName(JNIEnv *env, jclass clazz, jstring packageName)
{
    if (packageName == nullptr) {
        return;
    }

    const char *packageChars = env->GetStringUTFChars(packageName, nullptr);
    if (packageChars == nullptr) {
        return; // 内存不足
    }

    box::io::set_host_package_name(packageChars);

    // 用完必须释放！
    env->ReleaseStringUTFChars(packageName, packageChars);
}

#ifdef __cplusplus
}
#endif