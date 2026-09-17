#include <jni.h>
#include <string.h>

#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"

struct
{
    JavaVM *vm;
    jclass VMCoreClass;
    jmethodID redirectPath; // 在java部分定义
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
    static char result_buffer[PATH_MAX];

    JNIEnv *env = ensureEnvCreated();
    if (!env || !ori_path)
    {
        return ori_path;
    }

    jstring jpath = env->NewStringUTF(ori_path); // const char* -> jstring
    if (!jpath)
    {
        return ori_path;
    }

    jstring jresult = redirectPathJava(env, jpath); // 调用 redirectPathJava

    env->DeleteLocalRef(jpath); // 释放临时 jstring

    if (!jresult)
    {
        return ori_path;
    }

    const char *result_cstr = env->GetStringUTFChars(jresult, nullptr); // jstring -> const char*
    if (!result_cstr)
    {
        env->DeleteLocalRef(jresult);
        return ori_path;
    }

    // 复制到静态缓冲区
    strncpy(result_buffer, result_cstr, sizeof(result_buffer) - 1);
    result_buffer[sizeof(result_buffer) - 1] = '\0';

    // 释放资源
    env->ReleaseStringUTFChars(jresult, result_cstr);
    env->DeleteLocalRef(jresult);

    return result_buffer;
}




