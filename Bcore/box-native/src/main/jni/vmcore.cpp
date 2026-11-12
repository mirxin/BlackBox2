#include <jni.h>
#include <android/log.h>
#include <cstdlib>
#include <cstring>
#include <string>

#include "hide/fake_build.h"
#include "hide/hide_policy.h"
#include "hide/map_hider.h"
#include "io/io_hook.h"
#include "io/redirect.h"
#include "link/link_client.h"
#include "preload.h"
#include "syscall/syscall_hook.h"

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
Java_xin_micro_blackbox_client_VMCore_native_1initPreload(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::preload::run();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initIoRedirect(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::io::init_file_redirect_hooks();
}

// 覆写 android.os.Build 的静态字段（BRAND / MODEL / DEVICE ...）。
// 在 guest 进程 Java 侧调用，必须在 ART 已启动后、业务读取 Build 字段之前执行。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1fakeBuild(JNIEnv *env, jclass clazz)
{
    if (!box::hide::apply_fake_build(env))
    {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "fakeBuild: some Build fields were not applied");
    }
}


// 告诉 native 本进程的 vpid。这是 ART 进程的引导入口：zygote fork 出来的进程没有
// BOX_VPID 环境变量，Java 侧在 ClientConfig 到手后调这里补上；native 会立刻用这个
// vpid 向 link service 注册，并阻塞到 service 下发 clientconfig（目录前缀 / user id /
// 宿主包名 / 身份）为止。之后 io 重定向所需的配置就全齐了，不再需要 setUserId /
// setInternalDirectoryPrefix / setExternalDirectoryPrefix / setHostPackageName。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1setVpid(JNIEnv *env, jclass clazz, jint vpid)
{
    (void) env;
    (void) clazz;
    box::link::set_vpid(static_cast<int32_t>(vpid), /*wait_for_config=*/true);
}

// 设置 hide 策略位掩码（见 hide/hide_policy.h）。只在宿主进程有意义：策略由 link
// service 按 vpid 下发给访客进程。
//
// 注意：已经装上的 hook 不会被卸载，掩码只影响“之后每次回调是否真的改写”。
// 因此运行期关闭某一项是安全的，打开某一项则可能要重新初始化才完全生效。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1setHideFeatures(JNIEnv *env, jclass clazz, jint features)
{
    const uint32_t requested = static_cast<uint32_t>(features);
    box::hide::set_hide_features(requested);
    // 策略一改，之前基于旧策略做的视图自检就失效了；这里重跑一次，不通过就
    // 直接关掉 maps 改写，避免把不一致的视图继续交给扫描器。
    if (!box::hide::verify_map_view())
    {
        box::hide::set_map_hider_enabled(false);
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "setHideFeatures: map hider disabled after self-check failure");
    }
}

JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1getHideFeatures(JNIEnv *env, jclass clazz)
{
    return static_cast<jint>(box::hide::hide_features());
}

#ifdef __cplusplus
}
#endif