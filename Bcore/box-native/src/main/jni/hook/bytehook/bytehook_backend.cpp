#include "bytehook_backend.h"

#include <limits.h>
#include <string.h>

#include <atomic>
#include <mutex>
#include <new>

#include <bytehook.h>

#include "config/framework_config.h"
#include "hook/shadowhook/shadowhook_backend.h"
#include "log.h"
#include "syscall/syscall_scan.h"

namespace box::hook {
namespace {

std::once_flag g_init_once;
std::atomic<bool> g_ready{false};

// 长期任务：之后每个新加载的 ELF 都可能回调，记录必须活到进程结束。
struct TaskRecord {
    const char *symbol = nullptr;
    std::atomic<size_t> patched{0};
    // 放行的候选调用者数：区分「还没有 so 引用该符号」与「有候选却一个 GOT 都没改」。
    std::atomic<size_t> candidates{0};
};

void refresh_self_libraries() {
    if (!g_ready.load(std::memory_order_acquire)) {
        return;
    }
    for (size_t i = 0; i < box::config::self_library_count(); ++i) {
        const char *library = box::config::self_library_at(i);
        if (library != nullptr) {
            (void) bytehook_add_ignore(library);
        }
    }
}

void hooked_callback(bytehook_stub_t /*stub*/, int status_code,
                     const char * /*caller_path_name*/, const char * /*sym_name*/,
                     void * /*new_func*/, void * /*prev_func*/, void *arg) {
    auto *record = static_cast<TaskRecord *>(arg);
    if (status_code == BYTEHOOK_STATUS_CODE_OK) {
        record->patched.fetch_add(1, std::memory_order_relaxed);
    }
}

bool caller_allowed(const char *caller_path_name, void *arg) {
    auto *record = static_cast<TaskRecord *>(arg);
    if (caller_path_name == nullptr || caller_path_name[0] == '[') {
        return false;
    }
    if (!box::syscall_hook::is_app_so_path(caller_path_name)) {
        return false;
    }
    record->candidates.fetch_add(1, std::memory_order_relaxed);
    return true;
}

bool ensure_initialized() {
    std::call_once(g_init_once, [] {
        // ByteHook 的 dl-init 监视建立在 ShadowHook 的 linker 模块上。
        if (!shadowhook_prepare()) {
            LOGE("hook backend: shadowhook_init failed; PLT hook disabled");
            return;
        }

        // MANUAL：GOT 槽直接写 new_func。AUTOMATIC 要求替换函数自带 BYTEHOOK_STACK_SCOPE()。
        const int status = bytehook_init(BYTEHOOK_MODE_MANUAL, /*debug=*/false);
        if (status != BYTEHOOK_STATUS_CODE_OK) {
            LOGE("hook backend: bytehook_init failed: %d", status);
            return;
        }
        // 别人已按其它模式初始化过：GOT 里是 hub trampoline，继续装会撑爆帧栈。
        if (bytehook_get_mode() != BYTEHOOK_MODE_MANUAL) {
            return;
        }

        // 不给自己打补丁：换掉 libvmpreload 的 GOT 等于自己调自己。
        for (size_t i = 0; i < box::config::self_library_count(); ++i) {
            const char *library = box::config::self_library_at(i);
            if (library != nullptr) {
                (void) bytehook_add_ignore(library);
            }
        }

        g_ready.store(true, std::memory_order_release);
        box::config::set_publish_listener(&refresh_self_libraries);
    });
    return g_ready.load(std::memory_order_acquire);
}

bytehook_stub_t create_task(TaskRecord *record, const HookInstall &request) {
    if (request.replacement == nullptr || record->symbol == nullptr) {
        return nullptr;
    }
    void *replacement = reinterpret_cast<void *>(request.replacement);
    if constexpr (config::kPltScopeAll) {
        // 传 callee：ByteHook 会校验 GOT 旧值确实指向该库导出的同一函数。
        return bytehook_hook_all(request.callee, record->symbol, replacement,
                                 &hooked_callback, record);
    } else {
        return bytehook_hook_partial(&caller_allowed, record, request.callee,
                                     record->symbol, replacement, &hooked_callback,
                                     record);
    }
}

}  // namespace

bool bytehook_prepare() noexcept {
    return ensure_initialized();
}

size_t bytehook_install(const HookInstall &request, bool *registered) noexcept {
    if (registered != nullptr) {
        *registered = false;
    }
    if (!ensure_initialized()) {
        return 0;
    }

    auto *record = new (std::nothrow) TaskRecord();
    if (record == nullptr) {
        LOGE("hook plt: out of memory for %s", request.symbol);
        return 0;
    }
    record->symbol = request.symbol;

    bytehook_stub_t stub = create_task(record, request);

    // callee 解析不出导出地址时 ByteHook 会丢掉整个 task：有候选却零改写时去掉 callee 重试。
    if (stub != nullptr && request.callee != nullptr &&
        record->patched.load(std::memory_order_relaxed) == 0 &&
        record->candidates.load(std::memory_order_relaxed) > 0) {
        bytehook_unhook(stub);
        record->patched.store(0, std::memory_order_relaxed);
        record->candidates.store(0, std::memory_order_relaxed);

        HookInstall retry = request;
        retry.callee = nullptr;
        bytehook_stub_t retried = create_task(record, retry);
        if (retried == nullptr) {
            LOGE("hook plt: %s retry failed", request.symbol);
            return 0;
        }
        stub = retried;
    }

    if (stub == nullptr) {
        LOGE("hook plt: unable to register task for %s", request.symbol);
        return 0;
    }
    if (registered != nullptr) {
        *registered = true;
    }

    // 原始实现取调用方 dlsym 的库导出入口：GOT 旧值取决于链接顺序，可能已被他人换成代理。
    if (request.publish != nullptr && request.target != nullptr) {
        if (request.target == reinterpret_cast<void *>(request.replacement)) {
            LOGE("hook plt: %s: refusing to publish the replacement itself as the "
                 "original implementation",
                 request.symbol);
        } else {
            request.publish(reinterpret_cast<dobby_dummy_func_t>(request.target),
                            request.context);
        }
    }

    return record->patched.load(std::memory_order_relaxed);
}

}  // namespace box::hook
