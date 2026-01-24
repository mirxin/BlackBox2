// jni/jvm_hook.h
#ifndef _JVM_HOOK_H
#define _JVM_HOOK_H

#include <jni.h>
#include <vector>
#include <string>
#include <unordered_map>

namespace jvmhook {

// 方法Hook信息
struct HookInfo {
    jclass clazz;
    jmethodID originalMethod;
    bool isConstructor;
    std::string className;
    std::string methodName;
    std::string methodSig;
    int callbackId;
};

// Native Hook管理器
class HookManager {
public:
    static HookManager& getInstance();
    
    // 初始化
    bool init(JNIEnv* env);
    
    // Hook方法
    bool hookMethod(JNIEnv* env, 
                   const std::string& className,
                   const std::string& methodName,
                   const std::string& methodSig,
                   int callbackId);
    
    // Hook构造函数
    bool hookConstructor(JNIEnv* env,
                        const std::string& className,
                        const std::string& methodSig,
                        int callbackId);
    
    // 取消Hook
    bool unhook(int callbackId);
    
    // 调用Java回调
    void callBeforeHook(JNIEnv* env, int callbackId, jobject thisObj, jobjectArray args);
    void callAfterHook(JNIEnv* env, int callbackId, jobject thisObj, jobject result);
    void callThrowHook(JNIEnv* env, int callbackId, jobject thisObj, jobject throwable);
    
private:
    HookManager() = default;
    ~HookManager();
    
    // 替换方法实现
    bool replaceMethod(JNIEnv* env, HookInfo& info);
    
    // 通用的Hook处理函数
    static void handleHook(JNIEnv* env, HookInfo* info, jobject thisObj, jobjectArray args);
    
    // ART Hook
    bool artHookMethod(JNIEnv* env, HookInfo& info);
    
private:
    std::unordered_map<int, HookInfo> mHooks;
    std::unordered_map<jmethodID, HookInfo*> mMethodToHook;
    jobject mJavaCallback = nullptr;
    JavaVM* mJavaVM = nullptr;
    
    // ART运行时函数指针
    void* mArtLib = nullptr;
    void* (*mGetArtMethod)(jmethodID) = nullptr;
    void (*mSetEntryPoint)(void*, void*) = nullptr;
};

} // namespace jvmhook

#endif // _JVM_HOOK_H