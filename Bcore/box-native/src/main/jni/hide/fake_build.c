#include "hide/hide.h"

#include <jni.h>

#include "log.h"

typedef struct box_hide_build_override {
    const char *field;
    const char *value;
} box_hide_build_override_t;

// android.os.Build 上的静态字段覆盖表。
static const box_hide_build_override_t g_build_overrides[] = {
        {"BRAND", "samsung"},
        {"MANUFACTURER", "samsung"},
        {"MODEL", "SM-F9560"},
        {"PRODUCT", "q6q"},
        {"DEVICE", "q6q"},
        {"BOARD", "q6q"},
        {"HARDWARE", "qcom"},
};

// JNI 的 SetStatic*Field 不受 final 限制，也不需要反射的 hidden API 豁免。
//
// C: 旧实现直接用 C++ 的 env->FindClass() 等成员调用；C 里一律展开成
//    (*env)->Xxx(env, ...) 的 JNINativeInterface 函数表调用，语义完全相同。
bool box_hide_apply_fake_build(JNIEnv *env) {
    if (env == NULL) {
        return false;
    }

    // JNI 的类名必须使用斜杠形式（package/Class），点号会被 CheckJNI 判为非法类名而 abort。
    jclass build = (*env)->FindClass(env, "android/os/Build");
    if (build == NULL) {
        if ((*env)->ExceptionCheck(env)) {
            (*env)->ExceptionClear(env);
        }
        LOGE("fake_build: android/os/Build not found");
        return false;
    }

    bool all_applied = true;
    const size_t count = sizeof(g_build_overrides) / sizeof(g_build_overrides[0]);
    for (size_t i = 0; i < count; ++i) {
        jfieldID field = (*env)->GetStaticFieldID(env, build, g_build_overrides[i].field,
                                                  "Ljava/lang/String;");
        if (field == NULL) {
            if ((*env)->ExceptionCheck(env)) {
                (*env)->ExceptionClear(env);
            }
            LOGW("fake_build: Build.%s not found", g_build_overrides[i].field);
            all_applied = false;
            continue;
        }

        jstring value = (*env)->NewStringUTF(env, g_build_overrides[i].value);
        if (value == NULL) {
            if ((*env)->ExceptionCheck(env)) {
                (*env)->ExceptionClear(env);
            }
            LOGW("fake_build: unable to allocate value for Build.%s",
                 g_build_overrides[i].field);
            all_applied = false;
            continue;
        }

        (*env)->SetStaticObjectField(env, build, field, value);
        (*env)->DeleteLocalRef(env, value);
    }

    (*env)->DeleteLocalRef(env, build);
    return all_applied;
}
