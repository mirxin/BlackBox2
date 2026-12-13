#include "hook/backends.h"

#include <dlfcn.h>
#include <limits.h>
#include <pthread.h>
#include <string.h>

#include <shadowhook.h>

#include "log.h"

// ShadowHook inline 后端（MULTI 模式）。
//
// MULTI：入口只写 4 字节跳转，对短函数友好，但每 ELF 的 island 池有限。不用 SHARED
// （要手清帧栈）与 UNIQUE（同址一次，宿主进程易冲突）。

static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static _Atomic(bool) g_ready = false;

// 只有首次加载才触发 linker soinfo 扫描：提前 dlopen 会让 constructors_called 非 0
// 而失败，故仅在 init 报 12 后探测。
static const char g_probe_library_name[] = "libshadowhook_nothing.so";

static bool probe_library_loadable(void) {
    if (dlopen(g_probe_library_name, RTLD_NOW) != NULL) {
        return true;
    }

    Dl_info info;
    memset(&info, 0, sizeof(info));
    if (dladdr((void *) &probe_library_loadable, &info) == 0 || info.dli_fname == NULL) {
        return false;
    }
    const char *slash = strrchr(info.dli_fname, '/');
    if (slash == NULL) {
        return false;
    }
    const size_t directory_length = (size_t) (slash - info.dli_fname);
    if (directory_length + 1 + sizeof(g_probe_library_name) > PATH_MAX) {
        return false;
    }

    char path[PATH_MAX];
    memcpy(path, info.dli_fname, directory_length);
    path[directory_length] = '/';
    memcpy(path + directory_length + 1, g_probe_library_name, sizeof(g_probe_library_name));
    return dlopen(path, RTLD_NOW) != NULL;
}

static void log_hook_failure(const char *symbol, int error_number) {
    switch (error_number) {
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_EXIT:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_ENTER:
        case SHADOWHOOK_ERRNO_HOOK_ISLAND_REWRITE:
        case SHADOWHOOK_ERRNO_HOOK_DUP:
        case SHADOWHOOK_ERRNO_DUP:
        case SHADOWHOOK_ERRNO_MODE_CONFLICT:
            return;
        default:
            LOGE("hook inline: %s failed: %d - %s", symbol, error_number,
                 shadowhook_to_errmsg(error_number));
            return;
    }
}

static void shadowhook_init_once(void) {
    // 诊断日志走 init 参数：init 内部会用该参数覆盖全局优先级，事后 set 会被冲掉。
    const bool previous_debuggable = shadowhook_get_debuggable();
    const int status = shadowhook_init(SHADOWHOOK_MODE_MULTI, false);
    shadowhook_set_debuggable(previous_debuggable);

    if (status != 0) {
        const int error_number = shadowhook_get_errno();
        LOGE("hook backend: shadowhook_init failed: %d - %s", error_number,
             shadowhook_to_errmsg(error_number));
        switch (error_number) {
            case SHADOWHOOK_ERRNO_INIT_LINKER:
                if (probe_library_loadable()) {
                    LOGE("hook backend: %s is loadable, so sh_linker_init() failed "
                         "inside shadowhook (linker arch mismatch or soinfo layout "
                         "scan). PLT hook disabled; falling back to inline",
                         g_probe_library_name);
                } else {
                    LOGE("hook backend: %s is NOT loadable in this process; add it to "
                         "the shim/extraction lists and the APK jniLibs. PLT hook "
                         "disabled; falling back to inline",
                         g_probe_library_name);
                }
                break;
            case SHADOWHOOK_ERRNO_INIT_SAFE:
                LOGE("hook backend: shadowhook's safe module failed (libc symbol "
                     "lookup); PLT hook disabled");
                break;
            case SHADOWHOOK_ERRNO_DISABLED:
                LOGE("hook backend: shadowhook was disabled before init; PLT hook "
                     "disabled");
                break;
            default:
                break;
        }
        return;
    }

    atomic_store_explicit(&g_ready, true, memory_order_release);
}

bool box_hook_shadowhook_prepare(void) {
    pthread_once(&g_init_once, shadowhook_init_once);
    return atomic_load_explicit(&g_ready, memory_order_acquire);
}

box_hook_inline_outcome_t box_hook_shadowhook_install(const box_hook_install_t *request) {
    if (request->target == NULL) {
        LOGE("hook inline: %s: symbol not found", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (request->replacement == NULL) {
        LOGE("hook inline: %s: null replacement", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (!box_hook_shadowhook_prepare()) {
        return BOX_HOOK_INLINE_FAILED;
    }

    void *original = NULL;
    void *stub = shadowhook_hook_func_addr_2(request->target, (void *) request->replacement,
                                             &original, SHADOWHOOK_HOOK_WITH_MULTI_MODE);
    if (stub == NULL) {
        const int error_number = shadowhook_get_errno();
        log_hook_failure(request->symbol, error_number);
        // 入口已有代理但不能证明是何人所为：交给分发器按「已被他人改写」降级。
        if (error_number == SHADOWHOOK_ERRNO_HOOK_DUP ||
            error_number == SHADOWHOOK_ERRNO_DUP ||
            error_number == SHADOWHOOK_ERRNO_HOOK_MULTI_DUP ||
            error_number == SHADOWHOOK_ERRNO_MODE_CONFLICT) {
            return BOX_HOOK_INLINE_HOOKED_BY_OTHER;
        }
        return BOX_HOOK_INLINE_FAILED;
    }
    if (original == NULL || original == request->target) {
        shadowhook_unhook(stub);
        return original == NULL ? BOX_HOOK_INLINE_FAILED : BOX_HOOK_INLINE_HOOKED_BY_OTHER;
    }

    if (request->publish != NULL) {
        request->publish((dobby_dummy_func_t) original, request->context);
    }
    return BOX_HOOK_INLINE_INSTALLED;
}
