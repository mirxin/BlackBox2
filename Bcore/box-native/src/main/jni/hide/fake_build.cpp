#include "fake_build.h"

#include "hide/hide_policy.h"
#include "../log.h"

namespace box::hide {
namespace {

struct BuildOverride {
    const char *field;
    const char *value;
};

// android.os.Build 上的静态字段覆盖表。
constexpr BuildOverride kBuildOverrides[] = {
    {"BRAND", "samsung"},
    {"MANUFACTURER", "samsung"},
    {"MODEL", "SM-F9560"},
    {"PRODUCT", "q6q"},
    {"DEVICE", "q6q"},
    {"BOARD", "q6q"},
    {"HARDWARE", "qcom"},
};

}  // namespace

bool apply_fake_build(JNIEnv *env) {
    if (env == nullptr) {
        return false;
    }
    if (!hide_feature_enabled(kHideFakeBuild)) {
        LOGI("fake_build: disabled by hide policy");
        return true;
    }

    // JNI 的类名必须使用斜杠形式（package/Class），点号会被 CheckJNI 判为非法类名而 abort。
    jclass build = env->FindClass("android/os/Build");
    if (build == nullptr) {
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
        }
        LOGE("fake_build: android/os/Build not found");
        return false;
    }

    bool all_applied = true;
    for (const BuildOverride &entry : kBuildOverrides) {
        jfieldID field = env->GetStaticFieldID(build, entry.field, "Ljava/lang/String;");
        if (field == nullptr) {
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
            }
            LOGW("fake_build: Build.%s not found", entry.field);
            all_applied = false;
            continue;
        }

        jstring value = env->NewStringUTF(entry.value);
        if (value == nullptr) {
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
            }
            LOGW("fake_build: unable to allocate value for Build.%s", entry.field);
            all_applied = false;
            continue;
        }

        // JNI 的 SetStatic*Field 不受 final 限制，也不需要反射的 hidden API 豁免。
        env->SetStaticObjectField(build, field, value);
        env->DeleteLocalRef(value);
        // LOGI("fake_build: Build.%s = %s", entry.field, entry.value);
    }

    env->DeleteLocalRef(build);
    return all_applied;
}

}  // namespace box::hide
