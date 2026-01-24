// jni/hook_manager.cpp
#include "hook_manager.h"
#include "jvm_hook.h"
#include <jni.h>
#include <android/log.h>

// Use existing LOG_TAG defined elsewhere, or define if not defined
#ifndef LOG_TAG
#define LOG_TAG "HookManagerJNI"
#endif
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

using namespace jvmhook;

// Java类和方法缓存
static jclass gHookManagerClass = nullptr;
static jmethodID gGetCallbackMethod = nullptr;

// Native Hook服务实现
class NativeHookService : public IHookService {
public:
    NativeHookService(JNIEnv* env) {
        mEnv = env;
    }
    
    virtual ~NativeHookService() {}
    
    virtual bool hookConstructor(const std::string& className, 
                               const std::string& methodSig,
                               int callbackId) {
        return HookManager::getInstance().hookConstructor(mEnv, className, methodSig, callbackId);
    }
    
    virtual bool hookMethod(const std::string& className,
                          const std::string& methodName,
                          const std::string& methodSig,
                          int callbackId) {
        return HookManager::getInstance().hookMethod(mEnv, className, methodName, methodSig, callbackId);
    }
    
    virtual bool unhook(int callbackId) {
        return HookManager::getInstance().unhook(callbackId);
    }
    
    virtual bool hookFieldGet(const std::string& className,
                              const std::string& fieldName,
                              const std::string& fieldSig,
                              int callbackId) {
        // TODO: implement field get hook
        return false;
    }
    
    virtual bool hookFieldSet(const std::string& className,
                              const std::string& fieldName,
                              const std::string& fieldSig,
                              int callbackId) {
        // TODO: implement field set hook
        return false;
    }
    
private:
    JNIEnv* mEnv;
};

// JNI函数实现
extern "C" {

JNIEXPORT jboolean JNICALL
Java_xin_micro_jvmhooklib_HookManager_initNative(JNIEnv* env, jobject thiz) {
    LOGD("Initializing native hook manager");
    return HookManager::getInstance().init(env) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jobject JNICALL
Java_xin_micro_jvmhooklib_HookManager_getHookServiceNative(JNIEnv* env, jobject thiz) {
    // 创建Native服务对象并返回给Java层
    static NativeHookService* service = nullptr;
    if (!service) {
        service = new NativeHookService(env);
    }
    
    // 返回Binder对象（简化处理）
    jclass serviceClass = env->FindClass("xin/micro/jvmhooklib/HookManager$NativeHookService");
    jmethodID constructor = env->GetMethodID(serviceClass, "<init>", "(J)V");
    jobject javaService = env->NewObject(serviceClass, constructor, (jlong)service);
    
    return javaService;
}

JNIEXPORT void JNICALL
Java_xin_micro_jvmhooklib_HookManager_nativeHookCallback(JNIEnv* env, jobject thiz,
                                                       jint callbackId,
                                                       jobject thisObj,
                                                       jobjectArray args) {
    HookManager::getInstance().callBeforeHook(env, callbackId, thisObj, args);
}

} // extern "C"