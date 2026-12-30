/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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
