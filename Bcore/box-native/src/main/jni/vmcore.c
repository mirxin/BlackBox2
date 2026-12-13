#include <jni.h>

#include <android/log.h>
#include <stdbool.h>
#include <stdint.h>

#include "exec/exec.h"
#include "hide/hide.h"
#include "io/io.h"
#include "link/link.h"
#include "lsplant/lsplant-bridge.h"
#include "preload.h"

// libvmcore.so 的 JNI 入口。
//
// C: 旧实现是 vmcore.cpp（C++20）。改成 C11 后唯一的差异是 JNIEnv / JavaVM 的用法：
// C 里它们是「指向函数表的指针」的 typedef（jni.h 的非 __cplusplus 分支，
//   typedef const struct JNINativeInterface *JNIEnv;
//   typedef const struct JNIInvokeInterface *JavaVM;
// ），所以成员调用要写成 (*env)->Xxx(env, ...) 与 (*vm)->Xxx(vm, ...)，并且
// GetEnv 的 env 出参要显式转成 void **。
//
// 导出的 JNI 符号名逐字符不变（C_STYLE.md 第 7 节，Java 侧按名字绑定）：
//   JNI_OnLoad
//   Java_xin_micro_blackbox_client_VMCore_native_1initPreload
//   Java_xin_micro_blackbox_client_VMCore_native_1initIoRedirect
//   Java_xin_micro_blackbox_client_VMCore_native_1fakeBuild
//   Java_xin_micro_blackbox_client_VMCore_native_1setVpid

#define VMCORE_CLASS "xin/micro/blackbox/client/VMCore"
#define LOG_TAG "VMCoreJNI"

// C: 旧实现是文件作用域的结构体变量 `struct { JavaVM *vm; jclass VMCoreClass; } VMCore;`。
// C 里改成 static + g_ 前缀（C_STYLE.md 第 3 节：文件级全局用 g_ + snake_case，
// 字段用 snake_case）。它本来就没有出现在导出符号表里的意图，static 化不影响任何 ABI。
//
// 注意 VMCoreClass 只被赋值、从未被读取 —— 与旧实现一致（那是给后续 JNI 反查留的
// 全局引用），这里不删，保持行为与未释放的全局引用完全等价。
static struct {
    JavaVM *vm;
    jclass vmcore_class;
} g_vmcore;

// C: 旧实现的两个文件作用域函数 getEnv / ensureEnvCreated 是全局的（C++ 下会以
// _Z6getEnvV / _Z15ensureEnvCreatedv 出现在动态符号表里），但没有任何调用方，也不在
// 导出名单里。C 里按 C_STYLE.md 第 3 节「模块内部函数加 static」处理。
// __attribute__((unused))：两者当前都没有调用方（与旧实现一致），static 之后 clang 会
// 报 -Wunused-function。保留函数体而不是删除，是为了与旧实现逐字对应；属性只抑制警告，
// 不改变任何生成代码。
static JNIEnv *get_env(void) {
    JNIEnv *env = NULL;
    // JNIEnv 在 C 里是 const struct JNINativeInterface *，GetEnv 要 void ** 出参，
    // 必须显式强转（C 没有 reinterpret_cast）。
    (*g_vmcore.vm)->GetEnv(g_vmcore.vm, (void **)&env, JNI_VERSION_1_6);
    return env;
}

__attribute__((unused)) static JNIEnv *ensure_env_created(void) {
    JNIEnv *env = get_env();
    if (env == NULL) {
        (*g_vmcore.vm)->AttachCurrentThread(g_vmcore.vm, &env, NULL);
    }
    return env;
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    JNIEnv *env = NULL;
    (void)reserved;

    g_vmcore.vm = vm;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) {
        return JNI_EVERSION;
    }

    if (!InitLsplant(env)) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG,
                            "LSPlant initialization failed; continuing without it");
    }

    return JNI_VERSION_1_6;
}

//============ JNI Method ==============

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initPreload(JNIEnv *env, jclass clazz) {
    (void)clazz;
    g_vmcore.vmcore_class =
            (jclass)(*env)->NewGlobalRef(env, (*env)->FindClass(env, VMCORE_CLASS));
    box_preload_run();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1initIoRedirect(JNIEnv *env, jclass clazz) {
    (void)clazz;
    g_vmcore.vmcore_class =
            (jclass)(*env)->NewGlobalRef(env, (*env)->FindClass(env, VMCORE_CLASS));
    // execve hook 已从 io 的表里拆出来单列，宿主这条 JNI 路径要保持与
    // preload 一致：先 io，再 exec（execve 读 io 发布的重定向快照）。
    box_io_init_file_redirect_hooks();
    box_exec_preload_init();
}

// 覆写 android.os.Build 的静态字段
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1fakeBuild(JNIEnv *env, jclass clazz) {
    (void)clazz;
    if (!box_hide_apply_fake_build(env)) {
        __android_log_print(ANDROID_LOG_WARN, LOG_TAG,
                            "fakeBuild: some Build fields were not applied");
    }
}

// 告诉 native 本进程的 vpid。zygote fork 出来的进程没有 BOX_VPID 环境变量，Java 侧在
// ClientConfig 到手后调这里补上；native 立刻用这个 vpid 向 link service 注册并阻塞到
// service 下发 clientconfig（目录前缀 / user id / 宿主包名 / 身份）为止。
JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_VMCore_native_1setVpid(JNIEnv *env, jclass clazz, jint vpid) {
    (void)env;
    (void)clazz;
    // C: static_cast<int32_t> -> (int32_t)；/*wait_for_config=*/ 注释保留，true 原样传。
    box_link_set_vpid((int32_t)vpid, /*wait_for_config=*/true);
}
