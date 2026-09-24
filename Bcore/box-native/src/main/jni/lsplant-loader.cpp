#include "lsplant.hpp"

#include <dlfcn.h>
#include <string>

extern "C" bool InitLsPlant(JNIEnv *env) {
    lsplant::InitInfo info = {};
    info.inline_hooker = [](void *target, void *hooker) -> void * {
        (void)target;
        (void)hooker;
        return nullptr;
    };
    info.inline_unhooker = [](void *func) -> bool {
        (void)func;
        return true;
    };
    info.art_symbol_resolver = [](std::string_view symbol_name) -> void * {
        static void *libart = dlopen("libart.so", RTLD_NOW | RTLD_LAZY);
        if (libart == nullptr) {
            return nullptr;
        }
        return dlsym(libart, std::string(symbol_name).c_str());
    };
    info.art_symbol_prefix_resolver = [](std::string_view symbol_prefix) -> void * {
        (void)symbol_prefix;
        return nullptr;
    };

    return lsplant::Init(env, info);
}