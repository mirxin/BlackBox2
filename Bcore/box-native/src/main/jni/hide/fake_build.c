#include "hide/hide.h"

#include <jni.h>

#include "log.h"

typedef struct box_hide_build_override {
    const char *field;
    const char *value;
} box_hide_build_override_t;

static const box_hide_build_override_t g_build_overrides[] = {
        {"BRAND", "samsung"},
        {"MANUFACTURER", "samsung"},
        {"MODEL", "SM-F9560"},
        {"PRODUCT", "q6q"},
        {"DEVICE", "q6q"},
        {"BOARD", "q6q"},
        {"HARDWARE", "qcom"},
};

bool box_hide_apply_fake_build(JNIEnv *env) {
    if (env == NULL) {
        return false;
    }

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
