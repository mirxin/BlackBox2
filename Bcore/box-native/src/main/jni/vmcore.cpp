#include <jni.h>
#include <android/log.h>
#include <cstdlib>
#include <cstring>
#include <string>

#include "hide/fake_build.h"
#include "io/io_hook.h"
#include "io/redirect.h"
#include "preload.h"
#include "quit/quit.h"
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

    // 只要是加载了 libvmcore.so 的进程（宿主主进程 + 访客 stub 进程），
    // 立刻具备终止广播的接收能力；幂等，与 preload 里的 quit 模块互为兜底。
    box::quit::install_receiver();

    // registerMethod(env);
    return JNI_VERSION_1_6;
}

//============ JNI Method ==============

#ifdef __cplusplus
extern "C" {
#endif

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_initPreload(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::preload::run();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_initIORedirect(JNIEnv *env, jclass clazz)
{
    VMCore.VMCoreClass = (jclass)env->NewGlobalRef(env->FindClass(VMCORE_CLASS));
    box::io::init_file_redirect_hooks();
}

// 覆写 android.os.Build 的静态字段（BRAND / MODEL / DEVICE ...）。
// 在 guest 进程 Java 侧调用，必须在 ART 已启动后、业务读取 Build 字段之前执行。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_fakeBuild(JNIEnv *env, jclass clazz)
{
    if (!box::hide::apply_fake_build(env))
    {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "fakeBuild: some Build fields were not applied");
    }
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

// 宿主包名：宿主自身的私有目录不能被重定向进虚拟根（见 io/redirect.h）。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_setHostPackageName(JNIEnv *env, jclass clazz, jstring packageName)
{
    if (packageName == nullptr) {
        return;
    }

    const char *packageChars = env->GetStringUTFChars(packageName, nullptr);
    if (packageChars == nullptr) {
        return; // 内存不足
    }

    box::io::set_host_package_name(packageChars);

    // 用完必须释放！
    env->ReleaseStringUTFChars(packageName, packageChars);
}

// 终止广播（宿主侧入口）：把“自杀指令”广播给给定访客进程及其全部子进程。
//
// pids：宿主 Java 侧已知的访客进程 pid（ProcessRecord.pid）；传 null / 空数组时
//       退化为自动扫描 /proc 找 stub 进程。返回值是成功投递的进程数（fire-and-forget，
//       不等待目标真正退出，避免阻塞 AMS/Binder 回调线程）。
JNIEXPORT jint JNICALL
Java_xin_micro_blackbox_client_VMCore_broadcastQuitNative(JNIEnv *env, jclass clazz, jintArray pids)
{
    if (pids == nullptr)
    {
        return static_cast<jint>(box::quit::broadcast(nullptr, 0));
    }

    const jsize length = env->GetArrayLength(pids);
    if (length <= 0)
    {
        return static_cast<jint>(box::quit::broadcast(nullptr, 0));
    }

    jint *elements = env->GetIntArrayElements(pids, nullptr);
    if (elements == nullptr)
    {
        return 0; // 内存不足
    }

    const int delivered =
        box::quit::broadcast(elements, static_cast<size_t>(length));

    env->ReleaseIntArrayElements(pids, elements, JNI_ABORT); // 只读，无需回写
    return static_cast<jint>(delivered);
}

// 在当前进程内立即触发一次空指针写，以 native crash 结束进程。
// 主要给“宿主自己要退出访客环境”的场景用；正常终止路径走广播即可。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_crashCurrentProcessNative(JNIEnv *env, jclass clazz)
{
    box::quit::crash_current_process();
}

#ifdef __cplusplus
}
#endif