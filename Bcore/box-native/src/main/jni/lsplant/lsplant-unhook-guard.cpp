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

struct Entry {
    void *target_art_method;
    jobject backup;
};

std::mutex g_table_lock;
Entry *g_entries = nullptr;
size_t g_entry_count = 0;

std::mutex g_field_lock;
jfieldID g_art_method_field = nullptr;

std::mutex g_probe_lock;
bool g_probe_done = false;
bool g_opaque_ids = false;

jfieldID ResolveArtMethodField(JNIEnv *env)
{
    jclass executable = env->FindClass("java/lang/reflect/Executable");
    if (executable == nullptr) {
        env->ExceptionClear();
        executable = env->FindClass("java/lang/reflect/AbstractMethod");
    }
    if (executable == nullptr) {
        env->ExceptionClear();
        LOGW("cannot find Executable/AbstractMethod");
        return nullptr;
    }
    const jfieldID field = env->GetFieldID(executable, "artMethod", "J");
    env->DeleteLocalRef(executable);
    if (field == nullptr) {
        env->ExceptionClear();
        LOGW("Executable#artMethod not found");
    }
    return field;
}

jfieldID ArtMethodField(JNIEnv *env)
{
    std::lock_guard<std::mutex> lock(g_field_lock);
    if (g_art_method_field == nullptr) {
        g_art_method_field = ResolveArtMethodField(env);
    }
    return g_art_method_field;
}

void *ArtMethodOf(JNIEnv *env, jobject executable)
{
    const jfieldID field = ArtMethodField(env);
    if (field == nullptr || executable == nullptr) return nullptr;
    const jlong value = env->GetLongField(executable, field);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return nullptr;
    }
    return reinterpret_cast<void *>(static_cast<uintptr_t>(value));
}

bool SetArtMethodOf(JNIEnv *env, jobject executable, void *art_method)
{
    const jfieldID field = ArtMethodField(env);
    if (field == nullptr || executable == nullptr) return false;
    env->SetLongField(executable, field,
                      static_cast<jlong>(reinterpret_cast<intptr_t>(art_method)));
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    return true;
}

bool UsesOpaqueIds(JNIEnv *env, jobject target)
{
    std::lock_guard<std::mutex> lock(g_probe_lock);
    if (g_probe_done) return g_opaque_ids;

    const void *art_method = ArtMethodOf(env, target);
    if (art_method == nullptr) return false;

    const jmethodID id = env->FromReflectedMethod(target);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return false;
    }
    if (id == nullptr) return false;

    g_opaque_ids = reinterpret_cast<const void *>(id) != art_method;
    g_probe_done = true;
    LOGI("JNI id type: %s", g_opaque_ids ? "opaque" : "pointer");
    return g_opaque_ids;
}

size_t FindEntryIndex(void *target_art_method)
{
    for (size_t i = 0; i < g_entry_count; ++i) {
        if (g_entries[i].target_art_method == target_art_method) return i;
    }
    return g_entry_count;
}
}  // namespace

extern "C" void box_lsplant_unhook_guard_record(JNIEnv *env, jobject target, jobject backup)
{
    if (env == nullptr || target == nullptr || backup == nullptr) return;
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
            if (g_entry_count >= (SIZE_MAX / sizeof(Entry)) - 1) {
                index = g_entry_count;
            } else {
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
        }
        if (index != g_entry_count) {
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
    box_lsplant_unhook_redirect_t redirect = {};
    if (env == nullptr || target == nullptr) return redirect;
    if (!UsesOpaqueIds(env, target)) return redirect;

    redirect.target_art_method = ArtMethodOf(env, target);
    if (redirect.target_art_method == nullptr) return redirect;

    {
        std::lock_guard<std::mutex> lock(g_table_lock);
        const size_t index = FindEntryIndex(redirect.target_art_method);
        if (index != g_entry_count && g_entries[index].backup != nullptr) {
            redirect.backup = env->NewLocalRef(g_entries[index].backup);
        }
    }
    if (redirect.backup == nullptr) return redirect;

    redirect.saved_art_method = ArtMethodOf(env, redirect.backup);
    if (redirect.saved_art_method == nullptr) {
        env->DeleteLocalRef(redirect.backup);
        redirect.backup = nullptr;
        return redirect;
    }
    if (!SetArtMethodOf(env, redirect.backup, redirect.target_art_method)) {
        env->DeleteLocalRef(redirect.backup);
        redirect.backup = nullptr;
        return redirect;
    }
    redirect.applied = true;
    return redirect;
}

extern "C" void box_lsplant_unhook_guard_after_unhook(
        JNIEnv *env, const box_lsplant_unhook_redirect_t *redirect_ref, bool unhooked)
{
    if (env == nullptr || redirect_ref == nullptr) return;
    const box_lsplant_unhook_redirect_t &redirect = *redirect_ref;

    if (redirect.applied && redirect.backup != nullptr) {
        SetArtMethodOf(env, redirect.backup, redirect.saved_art_method);
    }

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
