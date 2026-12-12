#include "hook/backends.h"

#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <bytehook.h>

#include "config/config.h"
#include "log.h"
#include "syscall/syscall.h"

// ByteHook PLT/GOT 后端（MANUAL 模式）。
//
// 登记即长期任务，新加载的 ELF 靠 ShadowHook 的 dl-init 监视自动补。

static pthread_once_t g_init_once = PTHREAD_ONCE_INIT;
static _Atomic(bool) g_ready = false;

typedef struct box_hook_task_record {
    const char *symbol;
    _Atomic(size_t) patched;
    // 候选调用者数：区分「还没有 so 引用该符号」与「有候选却零改写」。
    _Atomic(size_t) candidates;
} box_hook_task_record_t;

static void refresh_self_libraries(void) {
    if (!atomic_load_explicit(&g_ready, memory_order_acquire)) {
        return;
    }
    for (size_t i = 0; i < box_config_self_library_count(); ++i) {
        const char *library = box_config_self_library_at(i);
        if (library != NULL) {
            (void) bytehook_add_ignore(library);
        }
    }
}

static void hooked_callback(bytehook_stub_t stub, int status_code,
                            const char *caller_path_name, const char *sym_name,
                            void *new_func, void *prev_func, void *arg) {
    box_hook_task_record_t *record = (box_hook_task_record_t *) arg;
    (void) stub;
    (void) caller_path_name;
    (void) sym_name;
    (void) new_func;
    (void) prev_func;
    if (status_code == BYTEHOOK_STATUS_CODE_OK) {
        atomic_fetch_add_explicit(&record->patched, 1, memory_order_relaxed);
    }
}

#if !BOX_HOOK_PLT_SCOPE_ALL
// 只在 BOX_HOOK_PLT_SCOPE_ALL 为 false 时用得到；为 true 时保留实现会触发
// -Wunused-function，故整段按宏裁掉。
static bool caller_allowed(const char *caller_path_name, void *arg) {
    box_hook_task_record_t *record = (box_hook_task_record_t *) arg;
    if (caller_path_name == NULL || caller_path_name[0] == '[') {
        return false;
    }
    if (!box_syscall_is_app_so_path(caller_path_name)) {
        return false;
    }
    atomic_fetch_add_explicit(&record->candidates, 1, memory_order_relaxed);
    return true;
}
#endif

static void bytehook_init_once(void) {
    if (!box_hook_shadowhook_prepare()) {
        LOGE("hook backend: shadowhook_init failed; PLT hook disabled");
        return;
    }

    // MANUAL：GOT 槽直接写 new_func；AUTOMATIC 要求替换函数自带 BYTEHOOK_STACK_SCOPE()。
    const int status = bytehook_init(BYTEHOOK_MODE_MANUAL, /*debug=*/false);
    if (status != BYTEHOOK_STATUS_CODE_OK) {
        LOGE("hook backend: bytehook_init failed: %d", status);
        return;
    }
    // 别人已按其它模式初始化：GOT 里是 hub trampoline，继续装会撑爆帧栈。
    if (bytehook_get_mode() != BYTEHOOK_MODE_MANUAL) {
        return;
    }

    for (size_t i = 0; i < box_config_self_library_count(); ++i) {
        const char *library = box_config_self_library_at(i);
        if (library != NULL) {
            (void) bytehook_add_ignore(library);
        }
    }

    atomic_store_explicit(&g_ready, true, memory_order_release);
    box_config_set_publish_listener(&refresh_self_libraries);
}

static bool ensure_initialized(void) {
    pthread_once(&g_init_once, bytehook_init_once);
    return atomic_load_explicit(&g_ready, memory_order_acquire);
}

static bytehook_stub_t create_task(box_hook_task_record_t *record,
                                   const box_hook_install_t *request) {
    if (request->replacement == NULL || record->symbol == NULL) {
        return NULL;
    }
    void *replacement = (void *) request->replacement;
#if BOX_HOOK_PLT_SCOPE_ALL
    return bytehook_hook_all(request->callee, record->symbol, replacement,
                             &hooked_callback, record);
#else
    return bytehook_hook_partial(&caller_allowed, record, request->callee, record->symbol,
                                 replacement, &hooked_callback, record);
#endif
}

bool box_hook_bytehook_prepare(void) {
    return ensure_initialized();
}

size_t box_hook_bytehook_install(const box_hook_install_t *request, bool *registered) {
    if (registered != NULL) {
        *registered = false;
    }
    if (!ensure_initialized()) {
        return 0;
    }

    box_hook_task_record_t *record = (box_hook_task_record_t *) calloc(1, sizeof(*record));
    if (record == NULL) {
        LOGE("hook plt: out of memory for %s", request->symbol);
        return 0;
    }
    // 原实现用 new(std::nothrow)，失败即返回；calloc 同样是零初始化（原子字段
    // 由 calloc 的零值承担，不需要显式 atomic_init）。
    record->symbol = request->symbol;

    bytehook_stub_t stub = create_task(record, request);

    // callee 解析不出导出地址时 ByteHook 会丢掉整个 task：有候选却零改写时去 callee
    // 重试。
    if (stub != NULL && request->callee != NULL &&
        atomic_load_explicit(&record->patched, memory_order_relaxed) == 0 &&
        atomic_load_explicit(&record->candidates, memory_order_relaxed) > 0) {
        bytehook_unhook(stub);
        atomic_store_explicit(&record->patched, 0, memory_order_relaxed);
        atomic_store_explicit(&record->candidates, 0, memory_order_relaxed);

        box_hook_install_t retry = *request;
        retry.callee = NULL;
        bytehook_stub_t retried = create_task(record, &retry);
        if (retried == NULL) {
            LOGE("hook plt: %s retry failed", request->symbol);
            return 0;
        }
        stub = retried;
    }

    if (stub == NULL) {
        LOGE("hook plt: unable to register task for %s", request->symbol);
        return 0;
    }
    if (registered != NULL) {
        *registered = true;
    }

    // 原始实现取 dlsym 的库导出入口：GOT 旧值取决于链接顺序，可能已被他人换成代理。
    if (request->publish != NULL && request->target != NULL) {
        if (request->target == (void *) request->replacement) {
            LOGE("hook plt: %s: refusing to publish the replacement itself as the "
                 "original implementation",
                 request->symbol);
        } else {
            request->publish((dobby_dummy_func_t) request->target, request->context);
        }
    }

    return atomic_load_explicit(&record->patched, memory_order_relaxed);
}
