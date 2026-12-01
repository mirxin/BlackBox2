#include "hook/hook.h"

#include <dlfcn.h>

#include <new>

#include "log.h"

namespace box {
namespace {

bool contains_address(void *const *addresses, size_t count, const void *target) {
    for (size_t i = 0; i < count; ++i) {
        if (addresses[i] == target) {
            return true;
        }
    }
    return false;
}

}  // namespace

Hook::Installer::Installer(const char *library_name)
    : library(library_name != nullptr ? library_name : "libc.so") {
    handle = dlopen(library, RTLD_NOW | RTLD_LOCAL);
    if (handle == nullptr) {
        LOGE("hook install: dlopen %s failed: %s", library, dlerror());
    }
}

// 不 dlclose：trampoline 指向这个库里的代码，关掉即崩溃。
Hook::Installer::~Installer() = default;

// 纯 inline 时同一地址只能补一次（arm64 上 *64 变体常与基础符号同址）；有 PLT 腿时
// 不能按地址去重 —— 别名在调用者 ELF 里是不同的 GOT 槽，inline 重复由 hook_backend 记录。
void *Hook::Installer::resolve(const char *name) {
    if (name == nullptr || handle == nullptr) {
        return nullptr;
    }
    void *target = dlsym(handle, name);
    if (target == nullptr) {
        return nullptr;
    }
    const bool duplicate = contains_address(seen, seen_count, target);
    if (!uses_plt_hook() && duplicate) {
        return nullptr;
    }
    if (!duplicate && seen_count < kMaxSeen) {
        seen[seen_count++] = target;
    }
    return target;
}

bool Hook::Installer::install_one(const Spec &spec, void *address) {
    const Install request{
        spec.symbol,
        library,
        address,
        spec.replacement,
        spec.publish,
        spec.context,
        spec.force_inline,
    };
    if (!Hook::install(request)) {
        return false;
    }
    ++installed_count;
    return true;
}

bool Hook::Installer::hook(const char *name, dobby_dummy_func_t replacement, Slot &slot,
                           bool force_inline) {
    const Spec spec = make_spec(name, replacement, slot, force_inline);
    return install(&spec, 1) == 1;
}

size_t Hook::Installer::install(const Spec *specs, size_t count) {
    if (!valid() || specs == nullptr) {
        return 0;
    }
    size_t installed_now = 0;
    for (size_t i = 0; i < count; ++i) {
        void *address = resolve(specs[i].symbol);
        if (address != nullptr && install_one(specs[i], address)) {
            ++installed_now;
        }
    }
    return installed_now;
}

}  // namespace box
