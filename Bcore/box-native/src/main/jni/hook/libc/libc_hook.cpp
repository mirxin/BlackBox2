#include "libc_hook.h"

#include <dlfcn.h>

#include "log.h"

namespace box::hook::libc {

Installer::Installer(const char *library) {
    const char *name = library != nullptr ? library : "libc.so";
    handle_ = dlopen(name, RTLD_NOW | RTLD_LOCAL);
    if (handle_ == nullptr) {
        LOGE("hook install: dlopen %s failed: %s", name, dlerror());
    }
}

Installer::~Installer() {
    // 故意不 dlclose：hook 与进程同生命周期，关闭 handle 只会让“库已卸载”的
    // 静态分析更混乱；libc 是常驻库，保留引用也不会造成额外内存占用。
}

void *Installer::resolve_unique(const char *name) {
    if (name == nullptr) {
        return nullptr;
    }
    void *target = dlsym(handle_, name);
    if (target == nullptr) {
        LOGW("hook install: dlsym %s failed: %s", name, dlerror());
        return nullptr;
    }

    // arm64 上 *64 变体（stat64/lstat64/creat64/scandir64/...）经常与基础符号
    // 指向同一地址，对同一地址重复 DobbyHook 会失败。无论后续安装成功与否都
    // 记录地址，避免同一地址的别名被反复尝试。
    for (const void *address : seen_) {
        if (address == target) {
            return nullptr;
        }
    }
    seen_.push_back(target);
    return target;
}

bool Installer::hook_raw(const char *name, dobby_dummy_func_t replacement,
                         dobby_dummy_func_t *out) {
    void *target = resolve_unique(name);
    if (target == nullptr) {
        return false;
    }
    if (!install_hook_raw(target, replacement, out, name)) {
        return false;
    }
    ++installed_;
    return true;
}

size_t Installer::install(const HookSpec *specs, size_t count) {
    if (!valid() || specs == nullptr) {
        return 0;
    }

    size_t installed_now = 0;
    for (size_t i = 0; i < count; ++i) {
        const HookSpec &spec = specs[i];
        void *target = resolve_unique(spec.symbol);
        if (target == nullptr) {
            continue;
        }

        dobby_dummy_func_t trampoline = nullptr;
        if (!install_hook_raw(target, spec.replacement, &trampoline, spec.symbol)) {
            continue;
        }
        // 先发布 trampoline，再计入成功：业务线程可能在任何时刻进入 hook。
        if (spec.publish != nullptr) {
            spec.publish(trampoline, spec.context);
        }
        ++installed_;
        ++installed_now;
    }
    return installed_now;
}

}  // namespace box::hook::libc
