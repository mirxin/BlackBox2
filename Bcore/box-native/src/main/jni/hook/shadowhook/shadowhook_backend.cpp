#include "shadowhook_backend.h"

#include <dlfcn.h>
#include <limits.h>
#include <string.h>

#include <atomic>
#include <mutex>

#include <shadowhook.h>

#include "log.h"

namespace box::hook {
namespace {

std::once_flag g_init_once;
std::atomic<bool> g_ready{false};

// 只有「首次加载」才会触发 shadowhook 内部的 linker soinfo 布局扫描；提前 dlopen 会让
// constructors_called 变成非 0，扫描必然失败。故仅在 init 报错 12 后探测。
constexpr char kProbeLibraryName[] = "libshadowhook_nothing.so";

bool probe_library_loadable() {
    if (dlopen(kProbeLibraryName, RTLD_NOW) != nullptr) {
        return true;
    }

    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&probe_library_loadable), &info) == 0 ||
        info.dli_fname == nullptr) {
        return false;
    }
    const char *slash = strrchr(info.dli_fname, '/');
    if (slash == nullptr) {
        return false;
    }
    const size_t directory_length = static_cast<size_t>(slash - info.dli_fname);
    if (directory_length + 1 + sizeof(kProbeLibraryName) > PATH_MAX) {
        return false;
    }

    char path[PATH_MAX];
    memcpy(path, info.dli_fname, directory_length);
    path[directory_length] = '/';
    memcpy(path + directory_length + 1, kProbeLibraryName, sizeof(kProbeLibraryName));
    return dlopen(path, RTLD_NOW) != nullptr;
}

void log_hook_failure(const char *symbol, int error_number) {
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

}  // namespace

bool shadowhook_prepare() noexcept {
    std::call_once(g_init_once, [] {
        // 诊断日志走 init 参数：init 内部会用该参数覆盖全局优先级，事后再 set 会被冲掉。
        const bool previous_debuggable = shadowhook_get_debuggable();
        const int status = shadowhook_init(SHADOWHOOK_MODE_MULTI, true);
        shadowhook_set_debuggable(previous_debuggable);

        if (status != 0) {
            // AAR 未导出 shadowhook_get_init_errno()，init 错误即当前 errno。
            const int error_number = shadowhook_get_errno();
            LOGE("hook backend: shadowhook_init failed: %d - %s", error_number,
                 shadowhook_to_errmsg(error_number));
            switch (error_number) {
                case SHADOWHOOK_ERRNO_INIT_LINKER:
                    if (probe_library_loadable()) {
                        LOGE("hook backend: %s is loadable, so sh_linker_init() failed "
                             "inside shadowhook (linker arch mismatch or soinfo layout "
                             "scan). PLT hook disabled; falling back to inline",
                             kProbeLibraryName);
                    } else {
                        LOGE("hook backend: %s is NOT loadable in this process; add it to "
                             "the shim/extraction lists and the APK jniLibs. PLT hook "
                             "disabled; falling back to inline",
                             kProbeLibraryName);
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

        g_ready.store(true, std::memory_order_release);
    });
    return g_ready.load(std::memory_order_acquire);
}

InlineOutcome shadowhook_install(const HookInstall &request) noexcept {
    if (request.target == nullptr) {
        LOGE("hook inline: %s: symbol not found", request.symbol);
        return InlineOutcome::kFailed;
    }
    if (request.replacement == nullptr) {
        LOGE("hook inline: %s: null replacement", request.symbol);
        return InlineOutcome::kFailed;
    }
    if (!shadowhook_prepare()) {
        return InlineOutcome::kFailed;
    }

    void *original = nullptr;
    void *stub = shadowhook_hook_func_addr_2(
            request.target, reinterpret_cast<void *>(request.replacement), &original,
            SHADOWHOOK_HOOK_WITH_MULTI_MODE);
    if (stub == nullptr) {
        const int error_number = shadowhook_get_errno();
        log_hook_failure(request.symbol, error_number);
        // 入口已存在代理，但不能证明是何人所为：交给分发器按「已被他人改写」降级。
        if (error_number == SHADOWHOOK_ERRNO_HOOK_DUP ||
            error_number == SHADOWHOOK_ERRNO_DUP ||
            error_number == SHADOWHOOK_ERRNO_HOOK_MULTI_DUP ||
            error_number == SHADOWHOOK_ERRNO_MODE_CONFLICT) {
            return InlineOutcome::kHookedByOther;
        }
        return InlineOutcome::kFailed;
    }
    if (original == nullptr || original == request.target) {
        shadowhook_unhook(stub);
        return original == nullptr ? InlineOutcome::kFailed
                                   : InlineOutcome::kHookedByOther;
    }

    if (request.publish != nullptr) {
        request.publish(reinterpret_cast<dobby_dummy_func_t>(original),
                        request.context);
    }
    return InlineOutcome::kInstalled;
}

}  // namespace box::hook
