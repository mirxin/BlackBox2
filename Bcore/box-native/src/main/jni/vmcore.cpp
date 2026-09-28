#include <jni.h>
#include <android/log.h>
#include <string>

extern "C" bool InitLsplant(JNIEnv *env);

#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"
#define LOG_TAG "VMCoreJNI"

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

    if (!InitLsplant(env))
    {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "LSPlant initialization failed; continuing without it");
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
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_initIORedirect(JNIEnv *env, jclass clazz)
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
    if (prefix == nullptr) {
        return;
    }

    const char *prefixChars = env->GetStringUTFChars(prefix, nullptr);
    if (prefixChars == nullptr) {
        return; // 内存不足
    }

    VMCore.internalDirectoryPrefix = prefixChars;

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

    VMCore.externalDirectoryPrefix = prefixChars;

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
#include <limits.h> //PATH_MAX定义 4096
#include <string>
#include <cstdlib>
#include <cctype>

static char *duplicateString(const std::string &value)
{
    char *result = static_cast<char *>(malloc(value.size() + 1));
    if (result == nullptr) {
        return nullptr;
    }
    memcpy(result, value.c_str(), value.size() + 1);
    return result;
}

static char *duplicateCString(const char *value)
{
    if (value == nullptr) {
        return nullptr;
    }
    return duplicateString(std::string(value));
}

static bool isDigits(const std::string &value)
{
    if (value.empty()) {
        return false;
    }
    for (char ch : value) {
        if (!std::isdigit(static_cast<unsigned char>(ch))) {
            return false;
        }
    }
    return true;
}

// redirectPathJava 的包装 
const char *redirectPathString(const char *ori_path)
{
    if (ori_path == nullptr) {
        return nullptr;
    }


    //有时会传入已经重定向完成的路径
    {
        const std::string path(ori_path);
        static const std::string kVirtualMarker = "/xin.micro.blackboxa64/virtual";
        if (path.find(kVirtualMarker) != std::string::npos) {
            return duplicateCString(ori_path);
        }
        static const std::string kVirtualMarker2 = "/xin.micro.blackboxa64/files/virtual";
        if (path.find(kVirtualMarker2) != std::string::npos) {
            return duplicateCString(ori_path);
        }
    }
    // return duplicateCString(ori_path);

    const std::string path(ori_path);
    const std::string internalBase = VMCore.internalDirectoryPrefix.empty() ? "" : VMCore.internalDirectoryPrefix;
    const std::string externalBase = VMCore.externalDirectoryPrefix.empty() ? "" : VMCore.externalDirectoryPrefix;

    auto normalizeRoot = [](const std::string &root) {
        std::string normalized = root;
        while (!normalized.empty() && normalized.back() == '/') {
            normalized.pop_back();
        }
        return normalized;
    };

    const std::string in_v = normalizeRoot(internalBase);
    const std::string ex_v = normalizeRoot(externalBase);
    const int userId = VMCore.userId >= 0 ? VMCore.userId : 0;

    auto redirectWithPrefix = [&](const std::string &prefix, const std::string &suffix,
                                 const std::string &mappedRoot) {
        std::string finalPath = mappedRoot;
        if (!finalPath.empty() && finalPath.back() != '/') {
            finalPath += "/";
        }
        finalPath += prefix;
        finalPath += suffix;
        return duplicateString(finalPath);
    };

    if (path.rfind("/data/user/", 0) == 0) {
        const std::string tail = path.substr(strlen("/data/user/"));
        if (!tail.empty()) {
            size_t slashPos = tail.find('/');
            const std::string user = slashPos == std::string::npos ? tail : tail.substr(0, slashPos);
            if (isDigits(user)) {
                const std::string suffix = slashPos == std::string::npos ? "" : tail.substr(slashPos);
                std::string finalPath = in_v + "/data/user/" + user + suffix;
                return duplicateString(finalPath);
            }
        }
    }

    if (path == "/data/data" || path.rfind("/data/data", 0) == 0) {
        const std::string suffix = path == "/data/data" ? "" : path.substr(strlen("/data/data"));
        std::string finalPath = in_v + "/data/user/" + std::to_string(userId) + suffix;
        return duplicateString(finalPath);
    }

    // 放行 /data/app/~~**/base.apk，不做重定向
    if (path.rfind("/data/app/~~", 0) == 0) {
        const size_t baseApkPos = path.rfind("/base.apk");
        if (baseApkPos != std::string::npos &&
            baseApkPos + strlen("/base.apk") == path.size()) {
            return duplicateCString(ori_path);
        }
    }

    if (path == "/data/app" || path.rfind("/data/app", 0) == 0) {
        const std::string suffix = path == "/data/app" ? "" : path.substr(strlen("/data/app"));
        std::string finalPath = in_v + "/data/app" + suffix;
        return duplicateString(finalPath);
    }

    if (path == "/sdcard" || path.rfind("/sdcard", 0) == 0) {
        const std::string suffix = path == "/sdcard" ? "" : path.substr(strlen("/sdcard"));
        std::string finalPath = ex_v + "/storage/emulated/" + std::to_string(userId) + suffix;
        return duplicateString(finalPath);
    }

    if (path.rfind("/storage/emulated/", 0) == 0) {
        const std::string tail = path.substr(strlen("/storage/emulated/"));
        if (!tail.empty()) {
            size_t slashPos = tail.find('/');
            const std::string user = slashPos == std::string::npos ? tail : tail.substr(0, slashPos);
            if (isDigits(user)) {
                const std::string suffix = slashPos == std::string::npos ? "" : tail.substr(slashPos);
                std::string finalPath = ex_v + "/storage/emulated/" + user + suffix;
                return duplicateString(finalPath);
            }
        }
    }

    return duplicateCString(ori_path);
}




