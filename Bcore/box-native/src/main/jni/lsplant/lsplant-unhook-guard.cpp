#include "lsplant-unhook-guard.h"

#include <android/log.h>

#include <cstdint>
#include <mutex>
#include <unordered_map>

#define LOG_TAG "LSPlantGuard"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace lsplant_unhook_guard {

namespace {

// 目标方法的 ArtMethod 指针 -> backup 那个 Method 对象的全局引用。
//
// 用 ArtMethod 指针做 key 而不是 jobject：同一个方法可以有多个反射对象，但它们共用
// 同一个 ArtMethod；而 java.lang.reflect.Member 的 equals/hashCode 跨对象并不可靠。
using BackupMap = std::unordered_map<void *, jobject>;

std::mutex g_lock;
BackupMap g_backups;

jfieldID g_art_method_field = nullptr;
std::once_flag g_field_once;

// 只在第一次看到真实目标时探测一次。
std::once_flag g_probe_once;
bool g_opaque_ids = false;

// java.lang.reflect.Executable#artMethod（long，存的是 ArtMethod*）。
//
// ART 的 ArtMethod::FromReflectedMethod 就是取 mirror::Executable 的 art_method_
// 成员，与这个 Java 字段是同一块存储，所以改这个字段等于改 ART 看到的东西。
// API < 26 上字段声明在 AbstractMethod。
//
// 缓存是安全的：opaque JNI id 下 fieldID 是按「声明类 + 槽位」编码的索引，
// 而这里查的声明类恒为同一个 Executable，所有 Method/Constructor 都继承该槽位。
void ResolveArtMethodField(JNIEnv *env) {
    jclass executable = env->FindClass("java/lang/reflect/Executable");
    if (executable == nullptr) {
        env->ExceptionClear();
        executable = env->FindClass("java/lang/reflect/AbstractMethod");
    }
    if (executable == nullptr) {
        env->ExceptionClear();
        LOGW("cannot find Executable/AbstractMethod");
        return;
    }

    jfieldID field = env->GetFieldID(executable, "artMethod", "J");
    env->DeleteLocalRef(executable);
    if (field == nullptr) {
        env->ExceptionClear();
        LOGW("Executable#artMethod not found");
        return;
    }

    g_art_method_field = field;
}

jfieldID ArtMethodField(JNIEnv *env) {
    std::call_once(g_field_once, [env] { ResolveArtMethodField(env); });
    return g_art_method_field;
}

void *ArtMethodOf(JNIEnv *env, jobject executable) {
    jfieldID field = ArtMethodField(env);
    if (field == nullptr || executable == nullptr) return nullptr;
    return reinterpret_cast<void *>(
            static_cast<std::uintptr_t>(env->GetLongField(executable, field)));
}

void SetArtMethodOf(JNIEnv *env, jobject executable, void *art_method) {
    jfieldID field = ArtMethodField(env);
    if (field == nullptr || executable == nullptr) return;
    env->SetLongField(executable, field,
                      static_cast<jlong>(reinterpret_cast<std::intptr_t>(art_method)));
}

// 判断 ART 是否在使用 opaque JNI id（宿主是可调试包 → JniIdType 在 Runtime::Start
// 里就被定成 kIndices，运行期无法改回指针模式）。
//
// 判据：指针模式下 env->FromReflectedMethod 直接返回 ArtMethod 指针，与字段里的值相同；
// opaque 模式下返回的是按声明类编码的奇数索引，必然不等。这里的目标是刚 hook 成功的
// 真实方法，它的 ArtMethod 仍在类的方法表里，所以这次编码本身是安全的。
bool UsesOpaqueIds(JNIEnv *env, jobject target) {
    std::call_once(g_probe_once, [env, target] {
        void *art_method = ArtMethodOf(env, target);
        if (art_method == nullptr) return;

        auto id = env->FromReflectedMethod(target);
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
            return;
        }

        g_opaque_ids =
                reinterpret_cast<void *>(reinterpret_cast<std::uintptr_t>(id)) != art_method;
        LOGI("JNI id type: %s", g_opaque_ids ? "opaque" : "pointer");
    });
    return g_opaque_ids;
}

jobject FindBackup(void *target_art_method) {
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_backups.find(target_art_method);
    return it == g_backups.end() ? nullptr : it->second;
}

}  // namespace

void Record(JNIEnv *env, jobject target, jobject backup) {
    if (env == nullptr || target == nullptr || backup == nullptr) return;
    // 指针模式下 lsplant 的 UnHook 本来就不会崩，不必改变行为。
    if (!UsesOpaqueIds(env, target)) return;

    void *target_art_method = ArtMethodOf(env, target);
    if (target_art_method == nullptr) return;
    if (ArtMethodOf(env, backup) == nullptr) return;

    jobject global = env->NewGlobalRef(backup);
    if (global == nullptr) return;

    jobject replaced = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        auto it = g_backups.find(target_art_method);
        if (it != g_backups.end()) {
            // 同一个目标重复 hook（正常被 lsplant 拒绝，走不到这里）—— 保留最新的 backup。
            replaced = it->second;
            it->second = global;
        } else {
            g_backups.emplace(target_art_method, global);
        }
    }
    if (replaced != nullptr) env->DeleteGlobalRef(replaced);
}

Redirect BeforeUnhook(JNIEnv *env, jobject target) {
    Redirect redirect;
    if (env == nullptr || target == nullptr) return redirect;
    if (!UsesOpaqueIds(env, target)) return redirect;

    redirect.target_art_method = ArtMethodOf(env, target);
    if (redirect.target_art_method == nullptr) return redirect;

    jobject stored = FindBackup(redirect.target_art_method);
    if (stored == nullptr) return redirect;

    // 自己再 pin 一个局部引用：登记表里那条是全局引用，别的线程同时 unhook 同一目标时
    // 会在 AfterUnhook 里被删掉，只用全局引用会有 use-after-free 的窗口。
    redirect.backup = env->NewLocalRef(stored);
    if (redirect.backup == nullptr) return redirect;

    redirect.saved_art_method = ArtMethodOf(env, redirect.backup);
    if (redirect.saved_art_method == nullptr) {
        env->DeleteLocalRef(redirect.backup);
        redirect.backup = nullptr;
        return redirect;
    }
    // 让 ART 编码 target 而不是 backup：backup 是 DexBuilder 现造的类里复制出来的
    // ArtMethod 副本，不在任何类的方法表里，编码它会让 EncodeGenericId 算出越界下标。
    // 改完以后 ART 编码出来的就是 target 的 id，与上游 06bd341 修复后一致。
    SetArtMethodOf(env, redirect.backup, redirect.target_art_method);
    redirect.applied = true;
    return redirect;
}

void AfterUnhook(JNIEnv *env, const Redirect &redirect, bool unhooked) {
    if (env == nullptr) return;

    // 先还原：此后 backup 对象又恢复成「指向自己那份 ArtMethod」的原样，
    // Java 侧留着的老 HookHandle 依然能正常 invokeOriginal。
    if (redirect.applied && redirect.backup != nullptr) {
        SetArtMethodOf(env, redirect.backup, redirect.saved_art_method);
    }

    // UnHook 失败（目标其实还挂着）时保留登记，否则下一次重试就没有映射可用了。
    if (!unhooked || redirect.target_art_method == nullptr) {
        if (redirect.backup != nullptr) env->DeleteLocalRef(redirect.backup);
        return;
    }

    jobject released = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        auto it = g_backups.find(redirect.target_art_method);
        if (it != g_backups.end()) {
            released = it->second;
            g_backups.erase(it);
        }
    }
    if (redirect.backup != nullptr) env->DeleteLocalRef(redirect.backup);
    if (released != nullptr) env->DeleteGlobalRef(released);
}

}  // namespace lsplant_unhook_guard
