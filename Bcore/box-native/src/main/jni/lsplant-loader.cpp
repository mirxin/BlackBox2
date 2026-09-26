#include <jni.h>

#include "lsplant-helper.h"
#include <dobby.h>

static void *DobbyInlineHook(
        void *target,
        void *replacement) {
    void *backup = nullptr;

    if (DobbyHook(target, (dobby_dummy_func_t)replacement, (dobby_dummy_func_t *)&backup) != RT_SUCCESS) {
        return nullptr;
    }

    return backup;
}

static bool DobbyInlineUnhook(void *target) {
    return DobbyDestroy(target) == RT_SUCCESS;
}

extern "C" bool InitLsplant(JNIEnv *env) {
    return lsplant_helper::Init(
            env,
            DobbyInlineHook,
            DobbyInlineUnhook,
            "MyGeneratedClass",
            "Dobby");
}