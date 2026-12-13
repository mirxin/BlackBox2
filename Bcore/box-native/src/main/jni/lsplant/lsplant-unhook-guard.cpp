#include "lsplant-bridge.h"

#include <android/log.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>

#define LOG_TAG "LSPlantGuard"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace box {
namespace {

// 登记表：目标方法的 ArtMethod 指针 -> backup 那个 Method 对象的全局引用。
//
// 用 ArtMethod 指针做 key 而不是 jobject：同一个方法可以有多个反射对象，但它们共用
// 同一个 ArtMethod；而 java.lang.reflect.Member 的 equals/hashCode 跨对象并不可靠。
//
// 表很小（每个方法一条），用 malloc 增长的数组 + 线性查找，比哈希容器少一层分配。
struct Entry {
    void *target_art_method;
    jobject backup;
};

std::mutex g_table_lock;
Entry *g_entries = nullptr;
size_t g_entry_count = 0;

std::mutex g_field_lock;
jfieldID g_art_method_field = nullptr;
bool g_field_resolved = false;

// 只在第一次看到真实目标时探测一次。
std::mutex g_probe_lock;
bool g_probe_done = false;
bool g_opaque_ids = false;

// java.lang.reflect.Executable#artMethod（long，存的是 ArtMethod*）。
//
// ART 的 ArtMethod::FromReflectedMethod 就是取 mirror::Executable 的 art_method_
// 成员，与这个 Java 字段是同一块存储，所以改这个字段等于改 ART 看到的东西。
// API < 26 上字段声明在 AbstractMethod。
//
// 缓存是安全的：opaque JNI id 下 fieldID 是按「声明类 + 槽位」编码的索引，
// 而这里查的声明类恒为同一个 Executable，所有 Method/Constructor 都继承该槽位。
void ResolveArtMethodField(JNIEnv *env)
{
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

    g_art_method_field = env->GetFieldID(executable, "artMethod", "J");
    env->DeleteLocalRef(executable);
    if (g_art_method_field == nullptr) {
        env->ExceptionClear();
        LOGW("Executable#artMethod not found");
    }
}

jfieldID ArtMethodField(JNIEnv *env)
{
    std::lock_guard<std::mutex> lock(g_field_lock);
    if (!g_field_resolved) {
        g_field_resolved = true;
        ResolveArtMethodField(env);
    }
    return g_art_method_field;
}

void *ArtMethodOf(JNIEnv *env, jobject executable)
{
    const jfieldID field = ArtMethodField(env);
    if (field == nullptr || executable == nullptr) return nullptr;
    return reinterpret_cast<void *>(static_cast<uintptr_t>(env->GetLongField(executable, field)));
}

void SetArtMethodOf(JNIEnv *env, jobject executable, void *art_method)
{
    const jfieldID field = ArtMethodField(env);
    if (field == nullptr || executable == nullptr) return;
    env->SetLongField(executable, field,
                      static_cast<jlong>(reinterpret_cast<intptr_t>(art_method)));
}

// 判断 ART 是否在使用 opaque JNI id（宿主是可调试包 → JniIdType 在 Runtime::Start
// 里就被定成 kIndices，运行期无法改回指针模式）。
//
// 判据：指针模式下 env->FromReflectedMethod 直接返回 ArtMethod 指针，与字段里的值相同；
// opaque 模式下返回的是按声明类编码的奇数索引，必然不等。这里的目标是刚 hook 成功的
// 真实方法，它的 ArtMethod 仍在类的方法表里，所以这次编码本身是安全的。
bool UsesOpaqueIds(JNIEnv *env, jobject target)
{
    std::lock_guard<std::mutex> lock(g_probe_lock);
    if (g_probe_done) return g_opaque_ids;
    g_probe_done = true;

    const void *art_method = ArtMethodOf(env, target);
    if (art_method == nullptr) return false;

    const jmethodID id = env->FromReflectedMethod(target);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }

    g_opaque_ids = reinterpret_cast<const void *>(reinterpret_cast<uintptr_t>(id)) != art_method;
    LOGI("JNI id type: %s", g_opaque_ids ? "opaque" : "pointer");
    return g_opaque_ids;
}

// 调用方必须已持有 g_table_lock。
size_t FindEntryIndex(void *target_art_method)
{
    for (size_t i = 0; i < g_entry_count; ++i) {
        if (g_entries[i].target_art_method == target_art_method) return i;
    }
    return g_entry_count;
}

}  // namespace

// C: 旧实现是 box::LsplantUnhookGuard 的三个静态成员函数 —— C++ 名字修饰后变成
//    _ZN3box18LsplantUnhookGuard6RecordEP7_JNIEnvP8_jobjectS4_ 这种形式，C 侧无法链接。
//    现在改成 extern "C" 的 box_lsplant_unhook_guard_*，对外只经 lsplant-bridge.h 声明。
//
// 函数体逐行保持原样，唯一差异是 C 没有引用：
//   * Redirect -> box_lsplant_unhook_redirect_t：字段逐个不变（void *target_art_method、
//     void *saved_art_method、jobject backup、bool applied），顺序也不变，所以两个语言
//     看到的是同一份内存布局（AArch64 下 8+8+8+1 字节，尾部填充对齐到 8）；
//   * before_unhook 仍按值返回整个结构体（旧实现也是按值返回 Redirect），返回路径一致；
//   * after_unhook 的 `const Redirect &` 改成 `const box_lsplant_unhook_redirect_t *`，
//     并在函数首行解引用成只读别名 —— 解引用一个 const 指针与绑定到 const 引用是同一
//     块存储，下面的代码一行都不用改。
extern "C" void box_lsplant_unhook_guard_record(JNIEnv *env, jobject target, jobject backup)
{
    if (env == nullptr || target == nullptr || backup == nullptr) return;
    // 指针模式下 lsplant 的 UnHook 本来就不会崩，不必改变行为。
    if (!UsesOpaqueIds(env, target)) return;

    void *target_art_method = ArtMethodOf(env, target);
    if (target_art_method == nullptr) return;
    if (ArtMethodOf(env, backup) == nullptr) return;

    jobject global = env->NewGlobalRef(backup);
    if (global == nullptr) return;

    jobject replaced = nullptr;
    bool stored = false;
    {
        std::lock_guard<std::mutex> lock(g_table_lock);
        size_t index = FindEntryIndex(target_art_method);
        if (index == g_entry_count) {
            Entry *grown = static_cast<Entry *>(
                    realloc(g_entries, (g_entry_count + 1) * sizeof(Entry)));
            if (grown != nullptr) {
                g_entries = grown;
                index = g_entry_count;
                g_entries[index].target_art_method = target_art_method;
                g_entries[index].backup = nullptr;
                ++g_entry_count;
            }
        }
        if (index != g_entry_count) {
            // 同一个目标重复 hook（正常被 lsplant 拒绝，走不到这里）—— 保留最新的 backup。
            replaced = g_entries[index].backup;
            g_entries[index].backup = global;
            stored = true;
        }
    }

    if (!stored) {
        env->DeleteGlobalRef(global);
        return;
    }
    if (replaced != nullptr) env->DeleteGlobalRef(replaced);
}

extern "C" box_lsplant_unhook_redirect_t box_lsplant_unhook_guard_before_unhook(JNIEnv *env,
                                                                                jobject target)
{
    box_lsplant_unhook_redirect_t redirect;
    redirect.target_art_method = nullptr;
    redirect.saved_art_method = nullptr;
    redirect.backup = nullptr;
    redirect.applied = false;

    if (env == nullptr || target == nullptr) return redirect;
    if (!UsesOpaqueIds(env, target)) return redirect;

    redirect.target_art_method = ArtMethodOf(env, target);
    if (redirect.target_art_method == nullptr) return redirect;

    jobject registered = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_table_lock);
        const size_t index = FindEntryIndex(redirect.target_art_method);
        if (index != g_entry_count) registered = g_entries[index].backup;
    }
    if (registered == nullptr) return redirect;

    // 自己再 pin 一个局部引用：登记表里那条是全局引用，别的线程同时 unhook 同一目标时
    // 会在 AfterUnhook 里被删掉，只用全局引用会有 use-after-free 的窗口。
    redirect.backup = env->NewLocalRef(registered);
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

extern "C" void box_lsplant_unhook_guard_after_unhook(
        JNIEnv *env, const box_lsplant_unhook_redirect_t *redirect_ref, bool unhooked)
{
    // C: 旧的 const Redirect & 参数改成 const 指针，解引用成只读别名后下面的代码
    //    一行都不用改。
    const box_lsplant_unhook_redirect_t &redirect = *redirect_ref;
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
        std::lock_guard<std::mutex> lock(g_table_lock);
        const size_t index = FindEntryIndex(redirect.target_art_method);
        if (index != g_entry_count) {
            released = g_entries[index].backup;
            g_entries[index] = g_entries[g_entry_count - 1];
            --g_entry_count;
        }
    }
    if (redirect.backup != nullptr) env->DeleteLocalRef(redirect.backup);
    if (released != nullptr) env->DeleteGlobalRef(released);
}

}  // namespace box
