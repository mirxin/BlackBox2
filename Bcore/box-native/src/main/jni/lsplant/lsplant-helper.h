#pragma once

#include <jni.h>

namespace box {

class LsplantHelper {
public:
    typedef void *(*InlineHooker)(void *target, void *replacement);
    typedef bool (*InlineUnhooker)(void *target);

    static bool Init(JNIEnv *env, InlineHooker inline_hooker, InlineUnhooker inline_unhooker,
                     const char *generated_class_name, const char *generated_source_name);
};

}  // namespace box
