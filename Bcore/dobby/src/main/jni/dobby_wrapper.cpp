#include <jni.h>
#include <android/log.h>
#include <fcntl.h>
#include <unistd.h>
#include <dlfcn.h>
#include <string.h>

#include "dobby.h"

#define LOG_TAG "DobbyWrapper"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// 定义原始open函数类型
typedef int (*open_func_t)(const char *pathname, int flags, mode_t mode);

// 保存原始open函数指针
static open_func_t original_open = nullptr;

// Hook后的open函数
static int hooked_open(const char *pathname, int flags, mode_t mode) {
    LOGI("open() called with path: %s, flags: %d, mode: %d", pathname, flags, mode);
    
    // 在这里可以添加自定义逻辑，例如阻止某些文件的访问
    if (strstr(pathname, "/proc/") == pathname) {
        LOGI("Blocked access to /proc/ file: %s", pathname);
        // 可以选择返回错误
        // errno = EACCES;
        // return -1;
    }
    
    // 调用原始open函数
    int result = original_open(pathname, flags, mode);
    LOGI("open() returned fd: %d", result);
    return result;
}

extern "C" {

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_dobby_DobbyManager_initHooks(JNIEnv *env, jobject thiz) {
    LOGI("Initializing Dobby hooks");
    
    // 获取libc.so中的open函数地址
    void *libc = dlopen("libc.so", RTLD_NOW);
    if (libc) {
        void *open_addr = dlsym(libc, "open");
        if (open_addr) {
            LOGI("Found open() at %p", open_addr);
            
            // 使用Dobby Hook open函数
            // DobbyHook 期望的函数类型是 dobby_dummy_func_t (void(*)())
            int ret = DobbyHook(open_addr, (dobby_dummy_func_t)hooked_open, (dobby_dummy_func_t *)&original_open);
            if (ret == 0) {
                LOGI("Successfully hooked open() with Dobby");
            } else {
                LOGE("Failed to hook open(): %d", ret);
            }
        } else {
            LOGE("Failed to find open() symbol");
        }
        dlclose(libc);
    } else {
        LOGE("Failed to open libc.so");
    }
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_dobby_DobbyManager_hookOpen(JNIEnv *env, jobject thiz) {
    // 重新Hook open（如果之前被卸载了）
    Java_xin_micro_blackbox_dobby_DobbyManager_initHooks(env, thiz);
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_dobby_DobbyManager_unhookOpen(JNIEnv *env, jobject thiz) {
    if (original_open) {
        // 恢复原始open函数
        void *open_addr = dlsym(dlopen("libc.so", RTLD_NOW), "open");
        if (open_addr) {
            int ret = DobbyDestroy(open_addr);
            if (ret == 0) {
                LOGI("Successfully unhooked open()");
                original_open = nullptr;
            } else {
                LOGE("Failed to unhook open(): %d", ret);
            }
        }
    }
}

} // extern "C"