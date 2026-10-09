#include <jni.h>
#include <android/log.h>
#include <cstdlib>
#include <cstring>
#include <string>

#include "io/io_hook.h"
#include "io/redirect.h"
#include "hide/map_hider.h"
#include "hide/memory_hider.h"

extern "C" bool InitLsplant(JNIEnv *env);
int install_mprotect_syscall_test_hook();
uint64_t get_mprotect_syscall_hit_count();

#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"
#define LOG_TAG "VMCoreJNI"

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
Java_xin_micro_blackbox_client_VMCore_init(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_client_VMCore_testMprotectHook(JNIEnv *env, jclass clazz)
{
    return install_mprotect_syscall_test_hook();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_initIORedirect(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    VMCore.redirectPath = env->GetStaticMethodID(VMCore.VMCoreClass, "getRedirectPath", "(Ljava/lang/String;)Ljava/lang/String;");
    box::io::init_file_redirect_hooks();
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_client_VMCore_hideModuleMemory(JNIEnv *env, jclass clazz, jstring moduleAbsolutePath)
{
    if (moduleAbsolutePath == nullptr) {
        return 0;
    }

    const char *absolutePath = env->GetStringUTFChars(moduleAbsolutePath, nullptr);
    if (absolutePath == nullptr) {
        return 0;
    }

    const int replacedRegions = box::hide::replace_module_mappings(absolutePath);
    env->ReleaseStringUTFChars(moduleAbsolutePath, absolutePath);
    return replacedRegions;
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_client_VMCore_installMapHider(JNIEnv *env, jclass clazz)
{
    // 安装 /proc/self/maps 的 read 过滤：把被 hook 拆散的 libart.so 等
    // 连续碎片重新合并成一行，隐藏 inline hook 留下的痕迹。
    return box::hide::install_map_hider();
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

#ifdef __cplusplus
}
#endif

//============ CallJavaSpace ============
//已弃用
jstring redirectPathJava(JNIEnv *env, jstring path)
{
    env = ensureEnvCreated();
    return (jstring)env->CallStaticObjectMethod(VMCore.VMCoreClass, VMCore.redirectPath, path);
}

//============ Utils ==============

static char *duplicateCString(const char *value)
{
    if (value == nullptr)
    {
        return nullptr;
    }
    const size_t length = strlen(value);
    char *result = static_cast<char *>(malloc(length + 1));
    if (result == nullptr)
    {
        return nullptr;
    }
    memcpy(result, value, length + 1);
    return result;
}

// redirectPathString 的兼容实现：
//   - 返回 malloc 内存，调用者负责 free（保持旧约定）；
//   - 规则本身已迁移到 io/redirect，且带线程安全配置。
const char *redirectPathString(const char *ori_path)
{
    if (ori_path == nullptr)
    {
        return nullptr;
    }

    std::string mapped;
    const char *source = ori_path;
    if (box::io::map_redirect_path(ori_path, mapped))
    {
        source = mapped.c_str();
    }
    return duplicateCString(source);
}
