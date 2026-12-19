#pragma once

#include <jni.h>

namespace box {

class LsplantUnhookGuard {
public:
    struct Redirect {
        void *target_art_method;
        void *saved_art_method;
        jobject backup;
        bool applied;
    };

    static void Record(JNIEnv *env, jobject target, jobject backup);
    static Redirect BeforeUnhook(JNIEnv *env, jobject target);
    static void AfterUnhook(JNIEnv *env, const Redirect &redirect, bool unhooked);
};

}  // namespace box
