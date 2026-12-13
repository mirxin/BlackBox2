#include "hook/backends.h"

#include <limits.h>
#include <pthread.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>

#include "config/config.h"
#include "hook/lsplt_bridge.h"
#include "log.h"
#include "syscall/syscall.h"

// LSPlt PLT/GOT 后端：无 dl-init 监视，靠 syscall 模块的加载观察者补登记；按
// (dev, inode) 定位，不用 callee。

typedef struct box_hook_pending_hook {
    const char *symbol;
    void *replacement;
} box_hook_pending_hook_t;

#define BOX_HOOK_LSPLT_MAX_HOOKS 256
#define BOX_HOOK_LSPLT_MAX_ELVES 128
#define LSPLT_BITMAP_WORDS ((BOX_HOOK_LSPLT_MAX_HOOKS + 63) / 64)

// start 变化 = 同一 inode 被 dlclose 后重新 dlopen：新映射没有旧补丁，位图必须清零。
typedef struct box_hook_known_elf {
    dev_t dev;
    ino_t inode;
    uintptr_t start;
    uint64_t registered[LSPLT_BITMAP_WORDS];  // 确认提交成功
    uint64_t pending[LSPLT_BITMAP_WORDS];     // 已入 LSPlt 队列、尚未确认
} box_hook_known_elf_t;

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static box_hook_pending_hook_t g_hooks[BOX_HOOK_LSPLT_MAX_HOOKS];
static int g_hook_count = 0;
static box_hook_known_elf_t g_elves[BOX_HOOK_LSPLT_MAX_ELVES];
static int g_elf_count = 0;
static bool g_ready = false;
static bool g_failed = false;  // 观察者注册失败后重试不会变好

static bool bit_get(const uint64_t *bits, int index) {
    return (bits[index / 64] & (uint64_t) 1 << (index % 64)) != 0;
}

static void bit_set(uint64_t *bits, int index) {
    bits[index / 64] |= (uint64_t) 1 << (index % 64);
}

// maps 一条映射是否值得补：私有、可读、offset == 0、路径非空且不是伪文件、不是本框架
// 自己加载的库。（LSPlt 也只在含 ELF 头的那段上找 .rel.plt，故只看 offset == 0。）
static bool map_entry_is_target(dev_t dev, ino_t inode, unsigned perms, bool is_private,
                                uint64_t offset, const char *path) {
    (void) dev;
    (void) inode;
    if (!is_private || (perms & PROT_READ) == 0 || offset != 0 || path == NULL ||
        path[0] == '\0' || path[0] == '[') {
        return false;
    }
    char stripped[PATH_MAX];
    const char *clean = box_syscall_strip_deleted_suffix(path, stripped, sizeof(stripped));
    const char *slash = strrchr(clean, '/');
    if (box_config_is_self_library(slash != NULL ? slash + 1 : clean)) {
        return false;
    }
#if !BOX_HOOK_PLT_SCOPE_ALL
    if (!box_syscall_is_app_so_path(clean)) {
        return false;
    }
#endif
    return true;
}

// 扫 maps 的回调：只负责登记 (dev, inode, start)，不做补丁。
typedef struct box_hook_discover_ctx {
    const char *overflow_path;
} box_hook_discover_ctx_t;

static bool discover_visit(dev_t dev, ino_t inode, uintptr_t start, uintptr_t end,
                           unsigned perms, bool is_private, uint64_t offset,
                           const char *path, void *context) {
    box_hook_discover_ctx_t *ctx = (box_hook_discover_ctx_t *) context;
    (void) end;
    if (!map_entry_is_target(dev, inode, perms, is_private, offset, path) || dev == 0 ||
        inode == 0) {
        return true;
    }

    int index = -1;
    for (int i = 0; i < g_elf_count; ++i) {
        if (g_elves[i].dev == dev && g_elves[i].inode == inode) {
            index = i;
            break;
        }
    }
    if (index >= 0) {
        box_hook_known_elf_t *known = &g_elves[index];
        if (known->start != start) {
            known->start = start;
            memset(known->registered, 0, sizeof(known->registered));
            memset(known->pending, 0, sizeof(known->pending));
        }
        return true;
    }
    if (g_elf_count >= BOX_HOOK_LSPLT_MAX_ELVES) {
        if (ctx->overflow_path == NULL) {
            ctx->overflow_path = path;
        }
        return false;  // 表满，停止扫描（与原实现 return 一致）
    }
    box_hook_known_elf_t *elf = &g_elves[g_elf_count++];
    elf->dev = dev;
    elf->inode = inode;
    elf->start = start;
    return true;
}

// 表满时原实现只记一次日志；这里把溢出路径带回调用点再打，避免在回调里刷屏。
static void discover_elves_locked(void) {
    box_hook_discover_ctx_t ctx;
    ctx.overflow_path = NULL;
    (void) box_lsplt_bridge_scan_maps(&discover_visit, &ctx);
    if (ctx.overflow_path != NULL) {
        LOGW("hook lsplt: ELF table full (%d), %s will not be patched", BOX_HOOK_LSPLT_MAX_ELVES,
             ctx.overflow_path);
    }
}

// 登记队列一次性消费（DoHook 后即 erase，与成败无关），故「交给它了」与「确认改好了」
// 分开记。
static bool commit_locked(void) {
    discover_elves_locked();

    for (int e = 0; e < g_elf_count; ++e) {
        box_hook_known_elf_t *elf = &g_elves[e];
        memset(elf->pending, 0, sizeof(elf->pending));
        for (int h = 0; h < g_hook_count; ++h) {
            if (bit_get(elf->registered, h)) {
                continue;
            }
            if (box_lsplt_bridge_register_hook(elf->dev, elf->inode, g_hooks[h].symbol,
                                               g_hooks[h].replacement)) {
                bit_set(elf->pending, h);
            }
        }
    }

    bool requested = false;
    for (int e = 0; e < g_elf_count && !requested; ++e) {
        for (int h = 0; h < g_hook_count; ++h) {
            if (bit_get(g_elves[e].pending, h)) {
                requested = true;
                break;
            }
        }
    }
    if (!requested) {
        return true;
    }

    if (!box_lsplt_bridge_commit_hook()) {
        for (int e = 0; e < g_elf_count; ++e) {
            memset(g_elves[e].pending, 0, sizeof(g_elves[e].pending));
        }
        LOGW("hook lsplt: CommitHook reported a failure; will retry on the next load");
        return false;
    }

    for (int e = 0; e < g_elf_count; ++e) {
        for (int h = 0; h < g_hook_count; ++h) {
            if (bit_get(g_elves[e].pending, h)) {
                bit_set(g_elves[e].registered, h);
            }
        }
        memset(g_elves[e].pending, 0, sizeof(g_elves[e].pending));
    }
    return true;
}

static int add_hook_locked(const box_hook_install_t *request) {
    for (int i = 0; i < g_hook_count; ++i) {
        if (g_hooks[i].replacement == (void *) request->replacement &&
            strcmp(g_hooks[i].symbol, request->symbol) == 0) {
            return i;
        }
    }
    if (g_hook_count >= BOX_HOOK_LSPLT_MAX_HOOKS) {
        LOGE("hook lsplt: hook table full (%d), %s not installed", BOX_HOOK_LSPLT_MAX_HOOKS,
             request->symbol);
        return -1;
    }
    g_hooks[g_hook_count].symbol = request->symbol;
    g_hooks[g_hook_count].replacement = (void *) request->replacement;
    return g_hook_count++;
}

static void on_library_loaded(const char *path) {
    if (path != NULL && path[0] != '\0') {
        char stripped[PATH_MAX];
        const char *clean =
                box_syscall_strip_deleted_suffix(path, stripped, sizeof(stripped));
        const char *slash = strrchr(clean, '/');
        if (box_config_is_self_library(slash != NULL ? slash + 1 : clean)) {
            return;
        }
    }
    pthread_mutex_lock(&g_mutex);
    if (!g_ready || g_hook_count == 0) {
        pthread_mutex_unlock(&g_mutex);
        return;
    }
    (void) commit_locked();
    pthread_mutex_unlock(&g_mutex);
}

static bool ensure_initialized(void) {
    pthread_mutex_lock(&g_mutex);
    if (g_ready) {
        pthread_mutex_unlock(&g_mutex);
        return true;
    }
    if (g_failed) {
        pthread_mutex_unlock(&g_mutex);
        return false;
    }
    if (!box_syscall_register_library_load_observer(&on_library_loaded)) {
        LOGE("hook lsplt: unable to register the library load observer");
        g_failed = true;
        pthread_mutex_unlock(&g_mutex);
        return false;
    }
    g_ready = true;
    pthread_mutex_unlock(&g_mutex);
    return true;
}

bool box_hook_lsplt_prepare(void) {
    return ensure_initialized();
}

bool box_hook_lsplt_install(const box_hook_install_t *request, bool *registered) {
    if (registered != NULL) {
        *registered = false;
    }
    if (!ensure_initialized()) {
        return false;
    }

    pthread_mutex_lock(&g_mutex);
    if (add_hook_locked(request) < 0) {
        pthread_mutex_unlock(&g_mutex);
        return false;
    }
    if (registered != NULL) {
        *registered = true;
    }
    (void) commit_locked();

    // 原始实现取 dlsym 的导出入口，并兜一层自递归保护。
    if (request->publish != NULL && request->target != NULL) {
        if (request->target == (void *) request->replacement) {
            LOGE("hook lsplt: %s: refusing to publish the replacement itself as the "
                 "original implementation",
                 request->symbol);
        } else {
            request->publish((dobby_dummy_func_t) request->target, request->context);
        }
    }
    pthread_mutex_unlock(&g_mutex);
    return true;
}
