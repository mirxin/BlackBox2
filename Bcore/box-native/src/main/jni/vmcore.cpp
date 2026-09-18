#include <jni.h>
#include <string.h>

#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"

struct
{
    JavaVM *vm;
    jclass VMCoreClass;
    jmethodID redirectPath; // 在java部分定义

    int32_t userId;
    std::string internalDirectoryPrefix;
    std::string externalDirectoryPrefix;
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
    // registerMethod(env);
    return JNI_VERSION_1_6;
}

//============ JNI Method ==============

#include "open_redirect.h"
#ifdef __cplusplus
extern "C" {
#endif
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_init(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    VMCore.redirectPath = env->GetStaticMethodID(VMCore.VMCoreClass, "getRedirectPath", "(Ljava/lang/String;)Ljava/lang/String;");
    init_file_redirect_hooks();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setUserId(JNIEnv *env, jclass clazz, jint userId)
{
    VMCore.userId = userId;
}



// /storage/emulated/*/Android/data/xin.micro.blackbox/virtual/
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setInternalDirectoryPrefix(JNIEnv *env, jclass clazz, jstring prefix)
{
    if (jstr == nullptr) {
        return;
    }

    const char *prefix = env->GetStringUTFChars(jstr, nullptr);
    if (prefix == nullptr) {
        return; // 内存不足
    }

    VMCore.internalDirectoryPrefix = prefix;//保存

    // 用完必须释放！
    env->ReleaseStringUTFChars(jstr, prefix);
}
// /data/data/xin.micro.blackbox/virtual/
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setExternalDirectoryPrefix(JNIEnv *env, jclass clazz, jstring prefix)
{
    if (jstr == nullptr) {
        return;
    }

    const char *prefix = env->GetStringUTFChars(jstr, nullptr);
    if (prefix == nullptr) {
        return; // 内存不足
    }

    VMCore.externalDirectoryPrefix = prefix;

    // 用完必须释放！
    env->ReleaseStringUTFChars(jstr, prefix);
}

#ifdef __cplusplus
}
#endif
//============ CallJavaSpace ============
jstring redirectPathJava(JNIEnv *env, jstring path)
{
    env = ensureEnvCreated();
    return (jstring)env->CallStaticObjectMethod(VMCore.VMCoreClass, VMCore.redirectPath, path);
}

//============ Utils ==============
#include <limits.h> //PATH_MAX定义 4096
// redirectPathJava 的包装 

const char *redirectPathString(const char *ori_path)
{
}




