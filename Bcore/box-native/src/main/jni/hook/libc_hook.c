#include "hook/hook.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"

// libc（或任意库）符号安装器。非线程安全：由单次安装线程独占。
//
// 原名 Hook::Installer 类；C 版是 box_hook_installer_t 结构体 + 一组 _init/_close
// 函数，对象语义靠调用方栈上分配承担。

static bool contains_address(void *const *addresses, size_t count, const void *target) {
    for (size_t i = 0; i < count; ++i) {
        if (addresses[i] == target) {
            return true;
        }
    }
    return false;
}

void box_hook_installer_init(box_hook_installer_t *installer, const char *library_name) {
    memset(installer, 0, sizeof(*installer));
    installer->library = library_name != NULL ? library_name : "libc.so";
    installer->handle = dlopen(installer->library, RTLD_NOW | RTLD_LOCAL);
    if (installer->handle == NULL) {
        LOGE("hook install: dlopen %s failed: %s", installer->library, dlerror());
    }
}

// 不 dlclose：trampoline 指向这个库里的代码，关掉即崩溃。
//
// 原实现是空析构函数（成员只是自动释放），这里保持「关闭不做任何事」的语义，
// 由调用方保证 handle 在进程结束前一直有效。
void box_hook_installer_close(box_hook_installer_t *installer) {
    (void) installer;
}

bool box_hook_installer_valid(const box_hook_installer_t *installer) {
    return installer->handle != NULL;
}

size_t box_hook_installer_installed_count(const box_hook_installer_t *installer) {
    return installer->installed_count;
}

// 纯 inline 时同一地址只能补一次（arm64 上 *64 变体常与基础符号同址）；有 PLT 腿时
// 不能按地址去重 —— 别名在调用者 ELF 里是不同的 GOT 槽，inline 重复由 hook_backend
// 记录。
static void *installer_resolve(box_hook_installer_t *installer, const char *name) {
    if (name == NULL || installer->handle == NULL) {
        return NULL;
    }
    void *target = dlsym(installer->handle, name);
    if (target == NULL) {
        return NULL;
    }
    const bool duplicate = contains_address(installer->seen, installer->seen_count, target);
    if (!box_hook_uses_plt() && duplicate) {
        return NULL;
    }
    if (!duplicate && installer->seen_count < BOX_HOOK_MAX_SEEN) {
        installer->seen[installer->seen_count++] = target;
    }
    return target;
}

static bool installer_install_one(box_hook_installer_t *installer,
                                  const box_hook_spec_t *spec, void *address) {
    box_hook_install_t request;
    request.symbol = spec->symbol;
    request.callee = installer->library;
    request.target = address;
    request.replacement = spec->replacement;
    request.publish = spec->publish;
    request.context = spec->context;
    request.force_inline = spec->force_inline;

    if (!box_hook_install_request(&request)) {
        return false;
    }
    ++installer->installed_count;
    return true;
}

bool box_hook_installer_hook(box_hook_installer_t *installer, const char *name,
                            dobby_dummy_func_t replacement, box_hook_slot_t *slot,
                            bool force_inline) {
    const box_hook_spec_t spec = box_hook_make_spec(name, replacement, slot, force_inline);
    return box_hook_installer_install(installer, &spec, 1) == 1;
}

size_t box_hook_installer_install(box_hook_installer_t *installer,
                                  const box_hook_spec_t *specs, size_t count) {
    if (!box_hook_installer_valid(installer) || specs == NULL) {
        return 0;
    }
    size_t installed_now = 0;
    for (size_t i = 0; i < count; ++i) {
        void *address = installer_resolve(installer, specs[i].symbol);
        if (address != NULL && installer_install_one(installer, &specs[i], address)) {
            ++installed_now;
        }
    }
    return installed_now;
}
