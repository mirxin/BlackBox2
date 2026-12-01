#include <jni.h>

#include <dobby.h>

#include "lsplant-helper.h"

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

extern "C" bool InitLsplant(JNIEnv *env)
{
    return box::LsplantHelper::Init(env, DobbyInlineHook, DobbyInlineUnhook, "MyGeneratedClass",
                                    "Dobby");
}
