#include <jni.h>

#include <android/log.h>

#include "hide/hide.h"
#include "io/io.h"
#include "link/link.h"
#include "preload.h"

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

    return JNI_VERSION_1_6;
}

//============ JNI Method ==============

#ifdef __cplusplus
extern "C" {
#endif

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initPreload(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::Preload::run();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initIoRedirect(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::Io::init_file_redirect_hooks();
}

// 覆写 android.os.Build 的静态字段（BRAND / MODEL / DEVICE ...）。
// 必须在 ART 已启动后、业务读取 Build 字段之前执行。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1fakeBuild(JNIEnv *env, jclass clazz)
{
    if (!box::Hide::apply_fake_build(env))
    {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "fakeBuild: some Build fields were not applied");
    }
}

// 告诉 native 本进程的 vpid。zygote fork 出来的进程没有 BOX_VPID 环境变量，Java 侧在
// ClientConfig 到手后调这里补上；native 立刻用这个 vpid 向 link service 注册并阻塞到
// service 下发 clientconfig（目录前缀 / user id / 宿主包名 / 身份）为止。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1setVpid(JNIEnv *env, jclass clazz, jint vpid)
{
    (void) env;
    (void) clazz;
    box::Link::set_vpid(static_cast<int32_t>(vpid), /*wait_for_config=*/true);
}

#ifdef __cplusplus
}
#endif
