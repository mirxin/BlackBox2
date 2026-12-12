#include <stdlib.h>
#include <unistd.h>

#include "config/config.h"
#include "hide/hide.h"
#include "hook/hook.h"
#include "io/io.h"
#include "link/link.h"
#include "log.h"
#include "preload.h"
#include "syscall/syscall.h"
#include "vm_vpid.h"

// 模块注册表。
//
// 全部状态用 malloc 出来的对象持有且永不释放：本库会被 LD_PRELOAD 进访客进程，
// 静态析构器在 fork 出来的父子进程里各跑一遍会踩 bionic 的 FORTIFY。
//
// C: 旧实现用函数内 static 的 std::mutex* / std::vector<ModuleEntry>*；C 里改成
//    惰性初始化的堆对象，首次使用时在锁内创建。

typedef struct preload_module {
    const char *name;
    box_preload_init_callback_t callback;
    int priority;
} preload_module_t;

static pthread_mutex_t g_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static preload_module_t *g_modules = NULL;
static size_t g_module_count = 0;
static size_t g_module_capacity = 0;
static bool g_has_run = false;

static bool registry_reserve(size_t wanted) {
    if (wanted <= g_module_capacity) {
        return true;
    }
    size_t next = g_module_capacity == 0 ? 8 : g_module_capacity * 2;
    while (next < wanted) {
        next *= 2;
    }
    preload_module_t *modules =
            (preload_module_t *)realloc(g_modules, next * sizeof(*modules));
    if (modules == NULL) {
        return false;
    }
    g_modules = modules;
    g_module_capacity = next;
    return true;
}

// 同名模块的判定：旧实现每次 register_module 都 push_back（不覆盖），这里保持一致 ——
// 但内置模块只注册一次，重复调用 box_preload_run 不会重复注册（在锁内检查 has_run
// 之外的路径），因此不需要去重。
static void push_module(const char *name, box_preload_init_callback_t callback, int priority) {
    if (!registry_reserve(g_module_count + 1)) {
        LOGE("preload: out of memory, cannot register module %s", name);
        return;
    }
    preload_module_t *entry = &g_modules[g_module_count++];
    entry->name = name != NULL ? name : "anonymous";
    entry->callback = callback;
    entry->priority = priority;
}

// priority 越小越先执行：link 必须先阻塞到 clientconfig 下发，其余模块都依赖它。
//
// 这里刻意不注册 crc：旧实现同样没有注册它（box_crc_preload_init 至今没有任何调用
// 点，只有 crc/crc.h 里的一句"优先级排在 hide / io / syscall 之后"的注释）。即使
// crc.h 里定义了 BOX_PRELOAD_PRIORITY_CRC，也不能因为"看起来应该注册"就加上 ——
// 加上等于启用一整个此前未启用的模块（进程内自读镜像重定向），那是行为变更，不是
// C 化。要启用它请单独提一个改动。
static void register_builtin_modules(void) {
    box_preload_register_module("link", &box_link_preload_init, BOX_PRELOAD_PRIORITY_LINK);
    box_preload_register_module("hide", &box_hide_preload_init, BOX_PRELOAD_PRIORITY_HIDE);
    box_preload_register_module("io", &box_io_preload_init, BOX_PRELOAD_PRIORITY_IO);
    box_preload_register_module("syscall", &box_syscall_preload_init,
                                BOX_PRELOAD_PRIORITY_SYSCALL);
}

// 插入排序：模块数是个位数，稳定排序能保证同优先级按注册顺序执行（旧实现如此）。
static void sort_by_priority(preload_module_t *modules, size_t count) {
    for (size_t i = 1; i < count; ++i) {
        const preload_module_t entry = modules[i];
        size_t j = i;
        while (j > 0 && modules[j - 1].priority > entry.priority) {
            modules[j] = modules[j - 1];
            --j;
        }
        modules[j] = entry;
    }
}

void box_preload_register_module(const char *name, box_preload_init_callback_t callback,
                                 int priority) {
    if (callback == NULL) {
        return;
    }
    pthread_mutex_lock(&g_registry_mutex);
    push_module(name, callback, priority);
    pthread_mutex_unlock(&g_registry_mutex);
}

int box_preload_run(void) {
    register_builtin_modules();

    // 取一份快照再排序：排序在锁外做，避免安装期回调（可能反过来注册模块）死锁。
    preload_module_t *modules = NULL;
    size_t count = 0;
    pthread_mutex_lock(&g_registry_mutex);
    if (g_has_run) {
        pthread_mutex_unlock(&g_registry_mutex);
        LOGD("preload: already executed; skip");
        return 0;
    }
    g_has_run = true;
    count = g_module_count;
    if (count > 0) {
        modules = (preload_module_t *)malloc(count * sizeof(*modules));
        if (modules != NULL) {
            memcpy(modules, g_modules, count * sizeof(*modules));
        } else {
            count = 0;
        }
    }
    pthread_mutex_unlock(&g_registry_mutex);

    sort_by_priority(modules, count);

    LOGI("preload: running %zu module(s) in pid %d", count, (int)getpid());

    box_hook_log_config();
    if (!box_hook_prepare()) {
        LOGW("preload: PLT hook backend unavailable; inline backend (%s) only",
             box_hook_inline_backend_name());
    }

    for (size_t i = 0; i < count; ++i) {
        LOGI("preload: initializing module %s (priority=%d)", modules[i].name,
             modules[i].priority);
        modules[i].callback();
    }
    free(modules);
    return (int)count;
}

// The preload process(client-subprocess) have `BOX_VPID` env variable, but the client-process doesn't
bool box_preload_is_enabled(void) {  // is_client-subprocess
    const char *value = getenv(BOX_PRELOAD_VPID_ENV_NAME);
    if (value == NULL || value[0] == '\0') {
        return false;
    }
    char *end = NULL;
    const long parsed = strtol(value, &end, 10);
    return end != value && parsed >= 0;
}

// ABI：宿主 exec hook 依赖这个符号名把构造函数指过来，改名即失效。
__attribute__((constructor)) void vm_preload_init(void) {
    if (!box_preload_is_enabled()) {
        return;
    }
    box_preload_run();
}
