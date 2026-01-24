// jni/jvm_hook.cpp
#include "jvm_hook.h"
#include "hook_manager.h"
#include <dlfcn.h>
#include <unistd.h>
#include <sys/mman.h>
#include <android/log.h>

#define LOG_TAG "JVMHook"
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace jvmhook {

HookManager& HookManager::getInstance() {
    static HookManager instance;
    return instance;
}

bool HookManager::init(JNIEnv* env) {
    mJavaVM = nullptr;
    env->GetJavaVM(&mJavaVM);
    
    // 加载ART运行时库
    mArtLib = dlopen("libart.so", RTLD_NOW);
    if (!mArtLib) {
        LOGE("Failed to load libart.so");
        return false;
    }
    
    // 获取ART函数
    mGetArtMethod = reinterpret_cast<void* (*)(jmethodID)>(
        dlsym(mArtLib, "_ZN3art9ArtMethod6FromMethodEP10_jmethodID")
    );
    
    mSetEntryPoint = reinterpret_cast<void (*)(void*, void*)>(
        dlsym(mArtLib, "_ZN3art9ArtMethod16SetEntryPointFromQuickCompiledCodeEPv")
    );
    
    if (!mGetArtMethod || !mSetEntryPoint) {
        LOGE("Failed to get ART functions");
        dlclose(mArtLib);
        return false;
    }
    
    LOGD("HookManager initialized successfully");
    return true;
}

bool HookManager::hookMethod(JNIEnv* env, 
                           const std::string& className,
                           const std::string& methodName,
                           const std::string& methodSig,
                           int callbackId) {
    // 查找类
    jclass clazz = env->FindClass(className.c_str());
    if (!clazz) {
        LOGE("Class not found: %s", className.c_str());
        return false;
    }
    
    // 查找方法
    jmethodID method = env->GetMethodID(clazz, methodName.c_str(), methodSig.c_str());
    if (!method) {
        method = env->GetStaticMethodID(clazz, methodName.c_str(), methodSig.c_str());
        if (!method) {
            LOGE("Method not found: %s.%s%s", 
                className.c_str(), methodName.c_str(), methodSig.c_str());
            env->DeleteLocalRef(clazz);
            return false;
        }
    }
    
    // 创建Hook信息
    HookInfo info;
    info.clazz = (jclass)env->NewGlobalRef(clazz);
    info.originalMethod = method;
    info.isConstructor = false;
    info.className = className;
    info.methodName = methodName;
    info.methodSig = methodSig;
    info.callbackId = callbackId;
    
    // 替换方法实现
    if (!replaceMethod(env, info)) {
        env->DeleteGlobalRef(info.clazz);
        return false;
    }
    
    // 保存Hook信息
    mHooks[callbackId] = info;
    mMethodToHook[method] = &mHooks[callbackId];
    
    LOGD("Hook method success: %s.%s%s, callbackId: %d",
        className.c_str(), methodName.c_str(), methodSig.c_str(), callbackId);
    
    env->DeleteLocalRef(clazz);
    return true;
}

bool HookManager::hookConstructor(JNIEnv* env,
                                const std::string& className,
                                const std::string& methodSig,
                                int callbackId) {
    // 查找类
    jclass clazz = env->FindClass(className.c_str());
    if (!clazz) {
        LOGE("Class not found: %s", className.c_str());
        return false;
    }
    
    // 查找构造函数
    jmethodID method = env->GetMethodID(clazz, "<init>", methodSig.c_str());
    if (!method) {
        LOGE("Constructor not found: %s%s", className.c_str(), methodSig.c_str());
        env->DeleteLocalRef(clazz);
        return false;
    }
    
    // 创建Hook信息
    HookInfo info;
    info.clazz = (jclass)env->NewGlobalRef(clazz);
    info.originalMethod = method;
    info.isConstructor = true;
    info.className = className;
    info.methodName = "<init>";
    info.methodSig = methodSig;
    info.callbackId = callbackId;
    
    // 替换方法实现
    if (!replaceMethod(env, info)) {
        env->DeleteGlobalRef(info.clazz);
        return false;
    }
    
    // 保存Hook信息
    mHooks[callbackId] = info;
    mMethodToHook[method] = &mHooks[callbackId];
    
    LOGD("Hook constructor success: %s%s, callbackId: %d",
        className.c_str(), methodSig.c_str(), callbackId);
    
    env->DeleteLocalRef(clazz);
    return true;
}

bool HookManager::replaceMethod(JNIEnv* env, HookInfo& info) {
    return artHookMethod(env, info);
}

bool HookManager::artHookMethod(JNIEnv* env, HookInfo& info) {
    // 获取ART Method对象
    void* artMethod = mGetArtMethod(info.originalMethod);
    if (!artMethod) {
        LOGE("Failed to get ART method");
        return false;
    }
    
    // 创建跳板函数
    static void* trampoline = nullptr;
    if (!trampoline) {
        // 分配可执行内存
        trampoline = mmap(nullptr, 4096, 
                         PROT_READ | PROT_WRITE | PROT_EXEC,
                         MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        
        if (trampoline == MAP_FAILED) {
            LOGE("Failed to allocate trampoline memory");
            return false;
        }
        
        // 生成跳板代码（ARM64示例）
        // 这里简化处理，实际需要根据架构生成不同的汇编代码
        uint32_t* code = static_cast<uint32_t*>(trampoline);
        // 保存上下文，跳转到通用处理函数
        // ... 汇编代码生成 ...
    }
    
    // 保存原始入口点
    uintptr_t* entryPoint = reinterpret_cast<uintptr_t*>(
        reinterpret_cast<uintptr_t>(artMethod) + 64); // ART方法结构体偏移
    
    // 替换入口点
    mSetEntryPoint(artMethod, trampoline);
    
    return true;
}

void HookManager::handleHook(JNIEnv* env, HookInfo* info, jobject thisObj, jobjectArray args) {
    HookManager& instance = getInstance();
    if (!info || !instance.mJavaVM) return;
    
    // 调用Java回调
    instance.callBeforeHook(env, info->callbackId, thisObj, args);
}

void HookManager::callBeforeHook(JNIEnv* env, int callbackId, jobject thisObj, jobjectArray args) {
    // 查找Java回调对象并调用
    jclass hookManagerClass = env->FindClass("xin/micro/jvmhooklib/HookManager");
    jmethodID getCallbackMethod = env->GetStaticMethodID(
        hookManagerClass, "getCallback", "(I)Lxin/micro/jvmhooklib/HookCallback;");
    
    jobject callback = env->CallStaticObjectMethod(hookManagerClass, getCallbackMethod, callbackId);
    if (!callback) return;
    
    jclass callbackClass = env->GetObjectClass(callback);
    jmethodID onBeforeMethod = env->GetMethodID(callbackClass, "onBefore",
        "(Ljava/lang/Object;[Ljava/lang/Object;)[Ljava/lang/Object;");
    
    env->CallObjectMethod(callback, onBeforeMethod, thisObj, args);
    
    env->DeleteLocalRef(hookManagerClass);
    env->DeleteLocalRef(callbackClass);
}

bool HookManager::unhook(int callbackId) {
    auto it = mHooks.find(callbackId);
    if (it == mHooks.end()) {
        LOGE("Hook not found for callbackId: %d", callbackId);
        return false;
    }
    HookInfo& info = it->second;
    // TODO: 恢复原始方法（需要保存原始入口点）
    // 目前仅清理资源
    JNIEnv* env = nullptr;
    if (mJavaVM) {
        mJavaVM->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (env) {
            env->DeleteGlobalRef(info.clazz);
        }
    }
    mMethodToHook.erase(info.originalMethod);
    mHooks.erase(it);
    LOGD("Unhook success: %d", callbackId);
    return true;
}

HookManager::~HookManager() {
    if (mArtLib) {
        dlclose(mArtLib);
    }
}

} // namespace jvmhook