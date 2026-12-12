// lsplant/ 的 JNI 入口桥接 TU（C++，C_STYLE.md 第 2 节允许的唯一例外之一）。
//
// 本文件只做两件事，不含任何业务逻辑：
//   1. 把 xin.micro.blackbox.lsplant.LSPlantHook 的三个 JNI 方法转调 lsplant::*；
//   2. 装配 lsplant 的初始化入口 InitLsplant（原 lsplant-loader.cpp 的内容并进来）。
//
// 为什么不能是 .c：lsplant::Hook / UnHook / IsHooked 的目标类型是
// java.lang.reflect.Executable、返回值是 ART 内部构造的 Method 对象，
// lsplant::Init 收的是 const InitInfo &（4 个 std::function + std::string_view），
// 这些都没有 C 等价物。C 侧只经 lsplant_bridge.h 看到 box_*/InitLsplant 这几个符号。

#include <jni.h>

#include <android/log.h>

#include <dobby.h>
#include <lsplant.hpp>

#include "lsplant_bridge.h"

#define LOG_TAG "LSPlantBridge"

// 本文件是 xin.micro.blackbox.lsplant.LSPlantHook 的 JNI 入口。
//
// lsplant 的 Hook/UnHook/IsHooked 接收的目标是 java.lang.reflect.Executable
// （API < 26 上是 AbstractMethod），Method 和 Constructor 都是它的实例，
// 所以下面几个入口同时服务普通方法和构造方法，不需要额外区分类型。
// 构造方法在 lsplant 内部通过 ArtMethod::IsConstructor() 识别，生成的 hooker 是
// void 实例方法，回调返回值会被丢弃。
//
// UnHook 前后包了一层 LsplantUnhookGuard（现在是对外名 box_lsplant_unhook_guard_*）：
// v6.4 的 lsplant 在 java-debuggable 运行时（opaque JNI id）做 unhook 会 SIGSEGV，
// 细节见 lsplant_bridge.h 与 lsplant-unhook-guard.cpp 的注释。

extern "C" {

JNIEXPORT jobject JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1hookMethod(JNIEnv *env, jclass clazz,
                                                              jobject target,
                                                              jobject hooker_object,
                                                              jobject callback_method)
{
    // clazz 由 JNI 约定传入（静态方法的 jclass），桥接层不使用它。
    (void)clazz;
    if (env == nullptr || target == nullptr || hooker_object == nullptr ||
        callback_method == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_hookMethod: invalid arguments");
        return nullptr;
    }

    jobject backup = lsplant::Hook(env, target, hooker_object, callback_method);
    if (backup != nullptr) {
        // 记下 target -> backup，UnHook 时需要靠它把 ART 的编码引回 target。
        // C: 旧调用是 box::LsplantUnhookGuard::Record；语义相同，只是改成 C 链接名。
        box_lsplant_unhook_guard_record(env, target, backup);
    }
    return backup;
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1unhookMethod(JNIEnv *env, jclass clazz,
                                                                jobject target)
{
    (void)clazz;
    if (env == nullptr || target == nullptr) {
        __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, "native_unhookMethod: invalid arguments");
        return false;
    }

    // C: Redirect 现在叫 box_lsplant_unhook_redirect_t，仍是按值保存、按 const 指针回传。
    const box_lsplant_unhook_redirect_t redirect =
            box_lsplant_unhook_guard_before_unhook(env, target);
    const bool result = lsplant::UnHook(env, target);
    box_lsplant_unhook_guard_after_unhook(env, &redirect, result);
    return result;
}

JNIEXPORT jboolean JNICALL
Java_xin_micro_blackbox_lsplant_LSPlantHook_native_1isHooked(JNIEnv *env, jclass clazz,
                                                            jobject target)
{
    (void)clazz;
    if (env == nullptr || target == nullptr) return false;
    return lsplant::IsHooked(env, target);
}

// ---------------------------------------------------------------------------
// lsplant 初始化装配（原 lsplant-loader.cpp，合并进本 TU）
// ---------------------------------------------------------------------------

// lsplant::InitInfo 要求 inline_hooker / inline_unhooker 是「返回原函数地址」的形式，
// Dobby 的 backup 出参正好是它；这里只做签名转换。
static void *DobbyInlineHook(void *target, void *replacement)
{
    void *backup = nullptr;
    if (DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(replacement),
                  reinterpret_cast<dobby_dummy_func_t *>(&backup)) != RT_SUCCESS) {
        return nullptr;
    }
    return backup;
}

static bool DobbyInlineUnhook(void *target)
{
    return DobbyDestroy(target) == RT_SUCCESS;
}

// C_STYLE.md 第 7 节：InitLsplant 是 ABI 符号名，vmcore.c 直接按这个名字调。
//
// C: 旧实现调 box::LsplantHelper::Init（类的静态成员函数，C++ 名字修饰）；
//    现在改成调 extern "C" 的 box_lsplant_init，参数与行为逐字一致。
//    Dobby 的两个包装函数是裸函数指针，正好匹配 box_lsplant_inline_hooker_t /
//    box_lsplant_inline_unhooker_t（typedef 与旧实现完全相同）。
bool InitLsplant(JNIEnv *env)
{
    return box_lsplant_init(env, DobbyInlineHook, DobbyInlineUnhook, "MyGeneratedClass",
                            "Dobby");
}

}  // extern "C"
