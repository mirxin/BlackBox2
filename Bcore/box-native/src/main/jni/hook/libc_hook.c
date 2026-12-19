#include "hook/hook.h"

#include <stdlib.h>
#include <string.h>

#include "common/xdl-bridge.h"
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
    // 不再 dlopen：安装器的调用方全是 libc.so，而 dlopen("libc.so") 走的还是应用
    // 自己的命名空间 —— 一个被 System.load 建了独立命名空间的插件进程里，这条调用
    // 会被 linker 直接拒绝（`library "libc.so" not found`），安装器随之整体失效。
    // xDL 直接解析已加载的 ELF，没有这个限制。
    installer->system_library = box_xdl_is_system_library(installer->library);
    if (installer->system_library) {
        installer->handle = box_xdl_system_handle(installer->library);
    } else {
        // 系统库以外的库名（调用方极少用）。句柄同样不释放：trampoline 指向该库内部
        // 的代码，关掉即崩（见 box_hook_installer_close）。
        installer->handle = box_xdl_open(installer->library, XDL_DEFAULT);
    }
    if (installer->handle == NULL) {
        LOGE("hook install: %s is not loaded in this process", installer->library);
    }
}

// 不关句柄：trampoline 指向这个库里的代码，句柄失效即崩溃。
//
// 系统库句柄由桥接层缓存到进程结束，根本不该关；系统库以外的句柄虽然由本安装器
// open，但 trampoline 指向那个库里的代码，关掉同样会崩 —— 所以这里一律不关，与旧
// 实现的空析构语义一致。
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
    // dlsym 的语义（只查 .dynsym）。安装器只装导出符号，这里不需要退到 .symtab：
    // 那要读一次磁盘、还可能解 xz，而结果一定是 NULL。
    void *target = box_xdl_sym_export(installer->handle, name, NULL);
    if (target == NULL && installer->system_library) {
        // API 24 之前 dlopen / dl_iterate_phdr / android_dlopen_ext 由 libdl.so 导出，
        // 而安装器统一按 "libc.so" 初始化；dl_iterate_phdr 的保底路径（hook linker 的
        // __loader_dl_iterate_phdr）在那种设备上就靠这一行了。
        target = box_xdl_system_sym(name, NULL);
    }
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
    box_hook_batch_begin();
    size_t installed_now = 0;
    for (size_t i = 0; i < count; ++i) {
        void *address = installer_resolve(installer, specs[i].symbol);
        if (address != NULL && installer_install_one(installer, &specs[i], address)) {
            ++installed_now;
        }
    }
    box_hook_batch_end();
    return installed_now;
}
