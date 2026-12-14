#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <sys/syscall.h>

#include "../log.h"
#include "BinarySyscallFinder.h"
#include "common/xdl-bridge.h"

// C: 旧文件是 box 命名空间下的无名 namespace + Syscall 静态成员。C 里的对应关系：
//    - std::atomic<T>            -> _Atomic T + atomic_*_explicit
//    - std::mutex + lock_guard   -> pthread_mutex_t + 手工 lock/unlock（单出口 goto done）
//    - std::condition_variable   -> pthread_cond_t（本文件只用无超时的 wait）
//    - std::thread + detach      -> pthread_create + pthread_detach
//    - std::unordered_set<void*> -> 本文件内的 box_syscall_ptr_set_t（指针数组线性查找）
//    - SuspendGuard / PatchGuard -> 显式 enter/leave 配对
//    - thread_local              -> static _Thread_local

#define BOX_SYSCALL_INSTRUMENT_PATCH_SIZE 16u
#define BOX_SYSCALL_MAX_PATCHED_PAGES 2
#define BOX_SYSCALL_PATCH_PAGE_CACHE_SIZE 16
#define BOX_SYSCALL_SKIP_LOG_BUDGET 8
#define BOX_SYSCALL_MAX_PENDING_LOADS 4
#define BOX_SYSCALL_PENDING_PATH_SIZE 512
#define BOX_SYSCALL_MAX_DEFERRED_PATHS 4
#define BOX_SYSCALL_SCAN_QUEUE_SIZE 8
#define BOX_SYSCALL_SCAN_POLL_INTERVAL_US 2000
#define BOX_SYSCALL_SCAN_POLL_ATTEMPTS 2500
#define BOX_SYSCALL_MASK_WORDS (BOX_SYSCALL_MASK_BITS / 64)

// ---------------------------------------------------------------------------
// svc 消费者位图 / 观察者表
// ---------------------------------------------------------------------------

static _Atomic uint64_t g_intercepted_syscalls[BOX_SYSCALL_MASK_WORDS] = {0};

typedef struct box_syscall_svc_observer_entry {
    int syscall_number;
    box_syscall_svc_observer_t observer;
} box_syscall_svc_observer_entry_t;

// 观察者表很小，注册只发生在初始化阶段：先写内容、再 release 递增计数发布，
// 读侧只 acquire 加载计数即可无锁遍历。
static box_syscall_svc_observer_entry_t g_svc_observers[BOX_SYSCALL_MAX_SVC_OBSERVERS];
static _Atomic int g_svc_observer_count = 0;
static pthread_mutex_t g_svc_observer_mutex = PTHREAD_MUTEX_INITIALIZER;

static box_syscall_library_load_observer_t
        g_library_load_observers[BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS] = {NULL};
static _Atomic int g_library_load_observer_count = 0;
static pthread_mutex_t g_library_load_observer_mutex = PTHREAD_MUTEX_INITIALIZER;

// 同步分派。调用点是 dlopen 的返回观察点：linker 已发布该 so，而调用方才
// 刚拿到句柄。Android 的 linker 在 dlopen 内部就跑完了 DT_INIT，所以这里
// 挡住的是「调用方拿到句柄之后的第一件事」。
static void dispatch_library_load_observers(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return;
    }
    const int count =
            atomic_load_explicit(&g_library_load_observer_count, memory_order_acquire);
    for (int i = 0; i < count; ++i) {
        const box_syscall_library_load_observer_t observer = g_library_load_observers[i];
        if (observer != NULL) {
            observer(path);
        }
    }
}

static bool any_intercepted_syscall(void) {
    for (int i = 0; i < BOX_SYSCALL_MASK_WORDS; ++i) {
        if (atomic_load_explicit(&g_intercepted_syscalls[i], memory_order_acquire) != 0) {
            return true;
        }
    }
    return false;
}

static bool any_library_load_observer(void) {
    return atomic_load_explicit(&g_library_load_observer_count, memory_order_acquire) > 0;
}

// 加载链路是否有人在等：要么有人要 svc 站点，要么有人要「加载完成」这一刻。
// 两者都没有时整条链路都可以跳过：装了也没有回调会跑，却要改写应用 SO 的
// 代码字节。
static bool load_tracking_needed(void) {
    return any_intercepted_syscall() || any_library_load_observer();
}

static pthread_mutex_t g_hook_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_install_mutex = PTHREAD_MUTEX_INITIALIZER;

// 所有 DobbyInstrument 目标共用一份登记表：Dobby 内部按目标地址建表，同一
// 地址装两次会破坏它搬运指令的状态。
//
// C: 旧实现是 std::unordered_set<void *>（只用到 insert / erase / 判成员）。
//    这里用指针数组线性查找：条目数等于被插桩的站点数（启动阶段几十到几百），
//    而每次插入本来就已经持 g_hook_mutex，线性查找的代价可以忽略。
typedef struct box_syscall_ptr_set {
    void **items;
    size_t count;
    size_t capacity;
} box_syscall_ptr_set_t;

static box_syscall_ptr_set_t g_instrumented = {NULL, 0, 0};

static size_t ptr_set_index_of(const box_syscall_ptr_set_t *set, void *item) {
    for (size_t i = 0; i < set->count; ++i) {
        if (set->items[i] == item) {
            return i;
        }
    }
    return SIZE_MAX;
}

// 必须在 g_hook_mutex 内调用。
//
// C: 旧实现 `g_instrumented.insert(target).second` 在 OOM 时抛 std::bad_alloc。
//    C 没有异常，所以把「已存在」「新插入」「登记失败」拆成三种返回值：已存在
//    照旧当成功（旧实现的 .second == false 分支），OOM 则降级为「本次不装」。
#define BOX_SYSCALL_PTR_SET_EXISTS 0
#define BOX_SYSCALL_PTR_SET_INSERTED 1
#define BOX_SYSCALL_PTR_SET_FAILED (-1)

static int ptr_set_insert(box_syscall_ptr_set_t *set, void *item) {
    if (ptr_set_index_of(set, item) != SIZE_MAX) {
        return BOX_SYSCALL_PTR_SET_EXISTS;
    }
    if (set->count >= set->capacity) {
        const size_t next = set->capacity == 0 ? 32 : set->capacity * 2;
        if (next > SIZE_MAX / sizeof(void *)) {
            return BOX_SYSCALL_PTR_SET_FAILED;
        }
        void **items = (void **)realloc(set->items, next * sizeof(*items));
        if (items == NULL) {
            return BOX_SYSCALL_PTR_SET_FAILED;
        }
        set->items = items;
        set->capacity = next;
    }
    set->items[set->count++] = item;
    return BOX_SYSCALL_PTR_SET_INSERTED;
}

// 必须在 g_hook_mutex 内调用。
static void ptr_set_erase(box_syscall_ptr_set_t *set, void *item) {
    const size_t index = ptr_set_index_of(set, item);
    if (index == SIZE_MAX) {
        return;
    }
    if (index + 1 < set->count) {
        memmove(set->items + index, set->items + index + 1,
                (set->count - index - 1) * sizeof(void *));
    }
    --set->count;
}

static bool g_hooks_installed = false;
static int g_hooks_count = 0;

// 同一页上的多个站点共用一次「能否加写权限」的预演结果。缓存只在一次扫描
// 期间有效（进入扫描时清空）。
static _Thread_local uintptr_t g_patch_page_cache[BOX_SYSCALL_PATCH_PAGE_CACHE_SIZE] = {0};
static _Thread_local bool g_patch_page_cache_ok[BOX_SYSCALL_PATCH_PAGE_CACHE_SIZE] = {false};
static _Thread_local int g_patch_page_cache_count = 0;

static void reset_patch_page_cache(void) {
    g_patch_page_cache_count = 0;
}

static void release_instrument_target(void *target) {
    pthread_mutex_lock(&g_hook_mutex);
    ptr_set_erase(&g_instrumented, target);
    pthread_mutex_unlock(&g_hook_mutex);
}

static _Atomic int g_suspend_depth = 0;

// 加载完成后处理 svc #0 的 visitor（由安装写入，安装完成后只读）。
static _Atomic(box_syscall_site_visitor_t) g_visitor = NULL;

// 入口观察点的安装状态。只在安装锁内修改。
static bool g_dlopen_watched = false;
static bool g_android_dlopen_ext_watched = false;

// 扫描期间再触发 dlopen 只透传，避免递归。
static _Thread_local bool g_in_scan = false;

static void on_load_return(void *address, DobbyRegisterContext *context);
static void on_syscall_instruction(void *address, DobbyRegisterContext *context);

// 宿主正在 fork / 注入暂停窗口时，加载事件与后台扫描都不动作。
static bool suspended(void) {
    return atomic_load_explicit(&g_suspend_depth, memory_order_acquire) > 0;
}

// C: 旧的 SuspendGuard 是「构造 +1 / 析构递减」的 RAII。C 里改成显式配对，
//    递减用 compare_exchange_weak 循环（与析构里的写法逐字对应）。
static void suspend_guard_enter(void) {
    atomic_fetch_add_explicit(&g_suspend_depth, 1, memory_order_acq_rel);
}

static void suspend_guard_leave(void) {
    int depth = atomic_load_explicit(&g_suspend_depth, memory_order_acquire);
    while (depth > 0 &&
           !atomic_compare_exchange_weak_explicit(&g_suspend_depth, &depth, depth - 1,
                                                  memory_order_acq_rel,
                                                  memory_order_acquire)) {
    }
}

static bool page_patchable_cached(uintptr_t address) {
    const uintptr_t page =
            address & ~((uintptr_t)box_syscall_page_size_bytes() - 1u);
    for (int i = 0; i < g_patch_page_cache_count; ++i) {
        if (g_patch_page_cache[i] == page) {
            return g_patch_page_cache_ok[i];  // 失败也缓存：同一页不必反复预演
        }
    }
    const bool ok = box_syscall_prepare_code_page_for_patch(address);
    if (g_patch_page_cache_count < BOX_SYSCALL_PATCH_PAGE_CACHE_SIZE) {
        g_patch_page_cache[g_patch_page_cache_count] = page;
        g_patch_page_cache_ok[g_patch_page_cache_count] = ok;
        ++g_patch_page_cache_count;
    }
    return ok;
}

// 跳过的站点在启动时会成百上千，全量 LOGW 会把 logd 与主线程一起拖慢。
static _Atomic int g_skip_log_budget = BOX_SYSCALL_SKIP_LOG_BUDGET;

static bool may_log_skip(void) {
    int remaining = atomic_load_explicit(&g_skip_log_budget, memory_order_relaxed);
    while (remaining > 0) {
        if (atomic_compare_exchange_weak_explicit(&g_skip_log_budget, &remaining,
                                                  remaining - 1, memory_order_relaxed,
                                                  memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

// 所有 DobbyInstrument 的唯一入口。目标并不可信：svc 站点来自扫描快照，
// 返回点/入口来自运行期寄存器。这里逐层验证，任何一层不过就放弃 —— 绝不
// 让 Dobby 往「不可写 / 已消失」的页 memcpy（它不检查返回值）。
//
// entry_symbol 区分目标的性质：函数入口按「短函数」严格判据（条件分支也算
// 结束），函数内部的 svc 站点与调用返回点只挡真正的终止指令。
static bool instrument_with_checks(void *target, dobby_instrument_callback_t handler,
                                  const char *what, bool entry_symbol) {
    if (target == NULL || handler == NULL) {
        return false;
    }

    bool ok = false;
    uint32_t before = 0;
    bool have_before = false;
    box_syscall_code_page_protection_t pages[BOX_SYSCALL_MAX_PATCHED_PAGES] = {0};
    size_t page_count = 0;
    box_syscall_patch_guard_t guard;
    guard.mutex = NULL;

    const uintptr_t address = (uintptr_t)target;
    if ((address & (sizeof(uint32_t) - 1u)) != 0) {
        if (may_log_skip()) {
            LOGW("syscall hook: skip %s at %p (unaligned)", what, target);
        }
        return false;
    }

    pthread_mutex_lock(&g_hook_mutex);
    const int insert_outcome = ptr_set_insert(&g_instrumented, target);
    pthread_mutex_unlock(&g_hook_mutex);
    if (insert_outcome != BOX_SYSCALL_PTR_SET_INSERTED) {
        // 已在表里：Dobby 那边也装过了，直接当成功（与旧实现的
        // `insert().second == false` 分支一致）。
        //
        // C: 旧实现在登记表 OOM 时会抛 std::bad_alloc；C 没有异常，这里把 OOM
        //    降级为「本次不装」而不是崩。
        if (insert_outcome == BOX_SYSCALL_PTR_SET_EXISTS) {
            return true;
        }
        LOGW("syscall hook: out of memory while registering %s at %p", what, target);
        return false;
    }

    // 1. Dobby 改写的 16 字节必须整段落在可读可执行的映射里。
    box_syscall_memory_range_state_t window;
    memset(&window, 0, sizeof(window));
    if (!box_syscall_query_memory_range(address, BOX_SYSCALL_INSTRUMENT_PATCH_SIZE, &window) ||
        !window.fully_mapped || !window.all_executable || !window.all_readable) {
        goto done;
    }

    // 2. patch 不能越出当前函数。入口处前 3 条出现任何控制流都说明函数很短
    //    （tee_arm64_read_cntvct 只有 isb;mrs;ret，patch 会吃掉下一个函数的
    //    isb，执行到入口即 SIGILL）；而 svc 站点后面紧跟错误处理尾是常态，
    //    那里只挡 ret/br/b。
    uint32_t head[4] = {0};
    if (box_syscall_read_self_memory(address, head, sizeof(head)) != sizeof(head)) {
        goto done;
    }
    const bool too_short =
            entry_symbol ? box_syscall_is_short_function_head(head) : box_syscall_has_terminator_in_head(head);
    if (too_short) {
        if (may_log_skip()) {
            LOGW("syscall hook: skip %s at %p (%s within %u bytes; "
                 "would clobber neighbour)",
                 what, target, entry_symbol ? "control flow" : "terminator",
                 (unsigned)BOX_SYSCALL_INSTRUMENT_PATCH_SIZE);
        }
        goto done;
    }

    // 3. 这一页要能 mprotect 成可写再恢复：只读文件映射会 EACCES。
    if (!page_patchable_cached(address)) {
        goto done;
    }

    // 4. 记下补丁前的首指令与页权限：前者用于事后确认 Dobby 真的写了补丁，
    //    后者用于抵消 Dobby 把页强制改成 r-x。
    have_before =
            box_syscall_read_self_memory(address, &before, sizeof(before)) == sizeof(before);
    page_count = box_syscall_capture_code_pages(address, BOX_SYSCALL_INSTRUMENT_PATCH_SIZE,
                                                pages, BOX_SYSCALL_MAX_PATCHED_PAGES);

    int result = RT_FAILED;
    box_syscall_patch_guard_enter(&guard);
    result = DobbyInstrument(target, handler);
    box_syscall_patch_guard_leave(&guard);
    // 5. DobbyCodePatch 无论成败都返回成功，且把目标页强行改成 r-x。原本
    //    rwx 的页（JIT、自解压、direct-patch 代码）被降权后再自写就是
    //    SIGSEGV，所以这里补回插桩前的权限。失败路径也要恢复：
    //    DobbyInstrument 在查重之前就把页降过权了。
    if (page_count != 0) {
        box_syscall_restore_code_pages(pages, page_count);
    }

    if (result != RT_SUCCESS) {
        LOGW("syscall hook: DobbyInstrument failed for %s at %p", what, target);
        goto done;
    }

    uint32_t after = 0;
    if (have_before &&
        box_syscall_read_self_memory(address, &after, sizeof(after)) == sizeof(after) &&
        after == before) {
        if (may_log_skip()) {
            LOGW("syscall hook: %s at %p looks unpatched after DobbyInstrument", what,
                 target);
        }
        goto done;
    }

    ok = true;

done:
    if (!ok) {
        release_instrument_target(target);
    }
    return ok;
}

static bool hook_syscall_site(const char *source, int syscall_number, void *site) {
    (void)source;
    if (site == NULL) {
        return true;
    }

    // 只插桩「现在就有消费者」的号：改写站点字节会破坏应用 SO 自带的完整性
    // 校验与特征码扫描，而那些号如果没有模块关心，运行期也是立刻返回。
    // -1（静态解不出号）同样跳过。
    if (syscall_number < 0) {
        return true;
    }
    if (!box_syscall_is_intercepted(syscall_number)) {
        return true;
    }

    // 扫描到安装之间站点可能被改写：首指令仍是 svc #0 才值得 patch。
    if (!box_syscall_is_syscall_instruction((uintptr_t)site)) {
        return true;
    }

    instrument_with_checks(site, on_syscall_instruction, "svc site",
                          /*entry_symbol=*/false);
    return true;
}

static void on_syscall_instruction(void *address, DobbyRegisterContext *context) {
    if (context == NULL) {
        return;
    }

    const int syscall_number = (int)context->general.regs.x8;

    // 快路径：没有任何模块登记过这个号，立刻返回，relay 继续执行原指令。
    if (!box_syscall_is_intercepted(syscall_number)) {
        return;
    }

    // 具体 syscall 的语义在 syscall/hooks 里，这里只负责分派。
    if (syscall_number == (int)__NR_mprotect) {
        box_syscall_on_mprotect(address, context);
    }

    box_syscall_dispatch_svc_observers(syscall_number, address, context);
}

// DobbyInstrument 的回调在「被 patch 的指令执行之前」触发，此时 x30 仍是
// 调用者的返回地址，Dobby 的 closure bridge 把它存进 lr，所以优先用 lr。
//
// 兜底：closure trampoline 用 `sub sp, #16 ; str x30, [sp, #8]` 把返回地址
// 存在原 SP 下方 8 字节，而 ctx->sp 记录的正是原 SP。
static uintptr_t caller_address(const DobbyRegisterContext *context) {
    if (context == NULL) {
        return 0;
    }
    if (context->lr != 0) {
        return (uintptr_t)context->lr;
    }
    if (context->sp < sizeof(uintptr_t) || (context->sp & (sizeof(uintptr_t) - 1)) != 0) {
        return 0;
    }
    const uintptr_t slot = (uintptr_t)context->sp - sizeof(uintptr_t);
    uintptr_t return_address = 0;
    // 栈可能已经不可读（协程切栈 / 栈已被回收）：直接解引用会崩。
    if (box_syscall_read_self_memory(slot, &return_address, sizeof(return_address)) !=
        sizeof(return_address)) {
        return 0;
    }
    return return_address;
}

// 一次「已进入 dlopen、还没返回」的加载记录。放在 thread_local 数组里：
// dlopen 在哪个线程进入就在哪个线程返回。
typedef struct box_syscall_pending_load {
    void *return_site;
    char path[BOX_SYSCALL_PENDING_PATH_SIZE];
} box_syscall_pending_load_t;

static _Thread_local box_syscall_pending_load_t g_pending_loads[BOX_SYSCALL_MAX_PENDING_LOADS];
static _Thread_local int g_pending_load_count = 0;

static void remove_pending_at(int index) {
    if (index < 0 || index >= g_pending_load_count) {
        return;
    }
    if (index + 1 < g_pending_load_count) {
        memmove(&g_pending_loads[index], &g_pending_loads[index + 1],
                sizeof(box_syscall_pending_load_t) * (g_pending_load_count - index - 1));
    }
    --g_pending_load_count;
}

// 在返回点装观察点。true 表示「现在可以观测这次加载的返回值」。
static bool instrument_return_site(void *site) {
    if (site == NULL) {
        return false;
    }
    // 同一个 `bl dlopen` 只装一次由 instrument_with_checks 的登记表保证。
    return instrument_with_checks(site, on_load_return, "loader return site",
                                 /*entry_symbol=*/false);
}

static void scan_after_load(const char *filename) {
    if (filename == NULL || filename[0] == '\0' || g_in_scan) {
        return;
    }
    const box_syscall_site_visitor_t visitor =
            atomic_load_explicit(&g_visitor, memory_order_acquire);
    if (visitor == NULL) {
        return;
    }
    // 没有任何消费者登记时，扫描只会消耗启动时间，装出来的站点也不会有
    // 回调跑 —— 直接跳过。
    if (!any_intercepted_syscall()) {
        return;
    }
    g_in_scan = true;
    reset_patch_page_cache();
    box_syscall_scan_loaded_library(filename, visitor);
    g_in_scan = false;
}

// 返回点装不上时的兜底队列：先记下路径，等下一次加载的入口回调再扫。
static pthread_mutex_t g_deferred_mutex = PTHREAD_MUTEX_INITIALIZER;
static char g_deferred_paths[BOX_SYSCALL_MAX_DEFERRED_PATHS][BOX_SYSCALL_PENDING_PATH_SIZE];
static int g_deferred_count = 0;

static void defer_scan(const char *filename) {
    if (filename == NULL || filename[0] == '\0') {
        return;
    }
    pthread_mutex_lock(&g_deferred_mutex);
    if (g_deferred_count >= BOX_SYSCALL_MAX_DEFERRED_PATHS) {
        memmove(&g_deferred_paths[0], &g_deferred_paths[1],
                sizeof(g_deferred_paths[0]) * (BOX_SYSCALL_MAX_DEFERRED_PATHS - 1));
        --g_deferred_count;
    }
    const int length = snprintf(g_deferred_paths[g_deferred_count],
                                sizeof(g_deferred_paths[0]), "%s", filename);
    if (length > 0 && length < (int)sizeof(g_deferred_paths[0])) {
        ++g_deferred_count;
    }
    pthread_mutex_unlock(&g_deferred_mutex);
}

static void drain_deferred(void) {
    char paths[BOX_SYSCALL_MAX_DEFERRED_PATHS][BOX_SYSCALL_PENDING_PATH_SIZE] = {{0}};
    int count = 0;
    pthread_mutex_lock(&g_deferred_mutex);
    count = g_deferred_count;
    g_deferred_count = 0;
    if (count > 0) {
        memcpy(paths, g_deferred_paths, sizeof(paths[0]) * (size_t)count);
    }
    pthread_mutex_unlock(&g_deferred_mutex);
    for (int i = 0; i < count; ++i) {
        scan_after_load(paths[i]);
    }
}

// 匿名可执行调用点（ART JIT code cache、加载器跳板等）不能装返回点：
// DobbyInstrument 会把 next-hop 算到页内别处，实测直接崩（pc == x17）。
// 改为把加载路径交给后台线程，等库真正加载完成后再扫。
//
// 就绪判据是「能在 dl_iterate_phdr 里找到这个库」：该调用需要 linker 锁，
// 加载线程还卡在 dlopen 里时它会阻塞，返回即说明加载已结束。绝不能在 maps
// 里一出现可执行段就 patch：那是在跟加载器抢同一份代码页。

// 轮询参数：2ms × 2500 ≈ 5 秒。超时基本可判定 dlopen 失败或库名匹配不上。

static pthread_mutex_t g_scan_queue_mutex = PTHREAD_MUTEX_INITIALIZER;
// C: 旧实现是 std::condition_variable，只用无超时的 wait(lock, pred)。C 里用
//    PTHREAD_COND_INITIALIZER（默认 CLOCK_REALTIME），没有 timedwait，因此不需要
//    pthread_condattr_setclock。谓词在循环里重判，与 wait(lock, pred) 等价。
static pthread_cond_t g_scan_queue_cv = PTHREAD_COND_INITIALIZER;
static char g_scan_queue[BOX_SYSCALL_SCAN_QUEUE_SIZE][BOX_SYSCALL_PENDING_PATH_SIZE];
static int g_scan_queue_count = 0;
static bool g_scan_worker_started = false;

// 库已加载完成（linker 可见）时扫描；还没就绪返回 -1，调用方稍后重试。
static int scan_library_when_linked(const char *wanted_path) {
    if (wanted_path == NULL || wanted_path[0] == '\0') {
        return 0;
    }
    const box_syscall_site_visitor_t visitor =
            atomic_load_explicit(&g_visitor, memory_order_acquire);
    if (visitor == NULL) {
        // 安装顺序被打乱才会走到这里；返回 0 会被上层当成「已扫过」。
        LOGW("syscall hook: %s: no scan visitor registered; scan skipped", wanted_path);
        return 0;
    }

    if (!box_syscall_is_library_linked(wanted_path)) {
        return -1;
    }

    // 就绪后复用 scan_loaded_library：它按 maps 找真实路径、做去重、逐段回调。
    return box_syscall_scan_loaded_library(wanted_path, visitor);
}

// 队列空时挂起而不是每 2ms 醒一次：这个线程活到进程结束，空转在 Doze /
// 后台进程里是纯耗电。
static bool scan_queue_pending(void) {
    return g_scan_queue_count > 0;
}

static void *scan_worker_thread(void *arg) {
    (void)arg;
    for (;;) {
        char path[BOX_SYSCALL_PENDING_PATH_SIZE] = {0};
        pthread_mutex_lock(&g_scan_queue_mutex);
        while (!scan_queue_pending()) {
            pthread_cond_wait(&g_scan_queue_cv, &g_scan_queue_mutex);
        }
        memcpy(path, g_scan_queue[0], sizeof(path));
        if (g_scan_queue_count > 1) {
            memmove(&g_scan_queue[0], &g_scan_queue[1],
                    sizeof(g_scan_queue[0]) * (size_t)(g_scan_queue_count - 1));
        }
        --g_scan_queue_count;
        pthread_mutex_unlock(&g_scan_queue_mutex);

        int scanned = -1;
        for (int i = 0; i < BOX_SYSCALL_SCAN_POLL_ATTEMPTS; ++i) {
            if (suspended()) {
                // 宿主正在 fork / 注入暂停窗口：不碰 linker、不 patch 代码段。
                usleep(BOX_SYSCALL_SCAN_POLL_INTERVAL_US);
                continue;
            }
            scanned = scan_library_when_linked(path);
            if (scanned >= 0) {
                break;
            }
            usleep(BOX_SYSCALL_SCAN_POLL_INTERVAL_US);
        }

        if (scanned < 0) {
            LOGW("syscall scan: %s never appeared in dl_iterate_phdr within %d ms; scan "
                 "skipped (dlopen failed or the name does not match)",
                 path,
                 (BOX_SYSCALL_SCAN_POLL_ATTEMPTS * BOX_SYSCALL_SCAN_POLL_INTERVAL_US) / 1000);
        }
    }
    return NULL;
}

static void enqueue_scan(const char *filename) {
    if (filename == NULL || filename[0] == '\0') {
        return;
    }
    pthread_mutex_lock(&g_scan_queue_mutex);
    if (g_scan_queue_count >= BOX_SYSCALL_SCAN_QUEUE_SIZE) {
        // 满了说明一直在加载：丢掉最旧的一条，新的更可能是我们要的。
        memmove(&g_scan_queue[0], &g_scan_queue[1],
                sizeof(g_scan_queue[0]) * (BOX_SYSCALL_SCAN_QUEUE_SIZE - 1));
        --g_scan_queue_count;
    }
    const int length =
            snprintf(g_scan_queue[g_scan_queue_count], sizeof(g_scan_queue[0]), "%s", filename);
    if (length > 0 && length < (int)sizeof(g_scan_queue[0])) {
        ++g_scan_queue_count;
    }
    if (g_scan_worker_started) {
        // 锁还持有：等 worker 重新检查谓词时计数已经加过，不会丢唤醒。
        pthread_cond_signal(&g_scan_queue_cv);
        pthread_mutex_unlock(&g_scan_queue_mutex);
        return;
    }
    g_scan_worker_started = true;
    pthread_mutex_unlock(&g_scan_queue_mutex);

    // C: 旧实现是 std::thread(...).detach() 外加 try/catch 兜底。C 里 pthread_create
    //    用返回值判断失败（没有异常），失败路径与 catch 分支一致：复位标志 + 告警。
    pthread_t thread;
    if (pthread_create(&thread, NULL, scan_worker_thread, NULL) != 0) {
        // 线程创建失败（极少见）：放回标志，下次 dlopen 再试。
        pthread_mutex_lock(&g_scan_queue_mutex);
        g_scan_worker_started = false;
        pthread_mutex_unlock(&g_scan_queue_mutex);
        LOGW("syscall scan: unable to start the background scan worker");
        return;
    }
    pthread_detach(thread);
}

typedef struct box_syscall_caller_path_context {
    uintptr_t caller;
    char *path;
    size_t size;
    bool mapped;
} box_syscall_caller_path_context_t;

static bool visit_caller_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_caller_path_context_t *ctx = (box_syscall_caller_path_context_t *)context;
    if (ctx->caller < entry->start || ctx->caller >= entry->end) {
        return true;
    }
    ctx->mapped = true;
    snprintf(ctx->path, ctx->size, "%s", entry->path);
    return false;
}

static void record_pending_load(const char *kind, const char *filename, uintptr_t caller) {
    if (filename == NULL || filename[0] == '\0') {
        return;  // dlopen(NULL, ...) 之类，没有新库
    }

    // 只关心应用 so：系统库、注入库、明显不是 so 的加载直接忽略。
    if (!box_syscall_is_worth_scanning(filename)) {
        return;
    }

    // 只看绝对路径：应用 so 由 android_dlopen_ext 用绝对路径加载；"libc.so"
    // 这类裸名是 linker/框架内部加载，扫它们只会白跑系统库。
    if (filename[0] != '/' || caller == 0) {
        return;
    }

    // caller 必须真的是一条可执行指令，否则不往那里装补丁。
    box_syscall_memory_range_state_t state;
    memset(&state, 0, sizeof(state));
    if (!box_syscall_query_memory_range(caller, sizeof(uint32_t), &state) ||
        !state.fully_mapped || !state.all_executable) {
        LOGW("syscall hook: %s(%s): caller %p is not executable; "
             "the load result cannot be observed",
             kind, filename, (void *)caller);
        return;
    }

    // 线程局部而不是栈上：本函数跑在 dlopen 入口回调里，而 dlopen 可能由
    // 栈很小的线程发起。
    static _Thread_local char caller_path[PATH_MAX];
    caller_path[0] = '\0';
    box_syscall_caller_path_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.caller = caller;
    ctx.path = caller_path;
    ctx.size = sizeof(caller_path);
    box_syscall_for_each_maps_entry(visit_caller_entry, &ctx);
    if (!ctx.mapped) {
        LOGW("syscall hook: %s(%s): caller %p is not inside any mapping; "
             "the load result cannot be observed",
             kind, filename, (void *)caller);
        return;
    }

    // [stack] / [heap] 这类特殊映射即使可执行也不能打补丁，否则等于往栈/堆
    // 数据上写分支指令。
    if (caller_path[0] == '[') {
        LOGW("syscall hook: %s(%s): caller %p is inside %s; refusing to patch it", kind,
             filename, (void *)caller, caller_path);
        return;
    }
    // 匿名可执行页（ART JIT cache 等）：不装返回点，交给后台线程。
    if (caller_path[0] != '/') {
        enqueue_scan(filename);
        return;
    }

    box_syscall_pending_load_t pending;
    memset(&pending, 0, sizeof(pending));
    const int length = snprintf(pending.path, sizeof(pending.path), "%s", filename);
    if (length < 0 || length >= (int)sizeof(pending.path)) {
        return;  // 路径过长，肯定不是要处理的应用 so
    }
    pending.return_site = (void *)caller;

    if (g_pending_load_count >= BOX_SYSCALL_MAX_PENDING_LOADS) {
        // 记录满了：丢掉最旧的一条（通常是失败/异常返回留下的残留）。
        remove_pending_at(0);
    }

    g_pending_loads[g_pending_load_count++] = pending;

    if (!instrument_return_site(pending.return_site)) {
        // 装不上返回点，这条记录永远不会被消费，立即回收避免槽位泄漏。
        remove_pending_at(g_pending_load_count - 1);
        LOGW("syscall hook: %s(%s): the load result will not be scanned this time", kind,
             filename);
        defer_scan(filename);
    }
}

static void on_dlopen_enter(void *address, DobbyRegisterContext *context) {
    (void)address;
    if (context == NULL || suspended()) {
        return;
    }
    // 没人等加载结果时不必记录：返回点插桩会改写调用方（应用 SO）的代码
    // 字节，而扫描出来的站点也不会有回调跑。
    if (!load_tracking_needed()) {
        return;
    }
    drain_deferred();
    record_pending_load("dlopen", (const char *)context->general.regs.x0,
                        caller_address(context));
}

static void on_android_dlopen_ext_enter(void *address, DobbyRegisterContext *context) {
    (void)address;
    if (context == NULL || suspended()) {
        return;
    }
    if (!load_tracking_needed()) {
        return;
    }
    drain_deferred();
    record_pending_load("android_dlopen_ext", (const char *)context->general.regs.x0,
                        caller_address(context));
}

static void on_load_return(void *address, DobbyRegisterContext *context) {
    if (context == NULL || suspended()) {
        return;
    }

    // 取出这个返回点对应的记录（嵌套 dlopen 时取最新的一条）。
    int index = -1;
    for (int i = g_pending_load_count - 1; i >= 0; --i) {
        if (g_pending_loads[i].return_site == address) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        return;  // 这条指令不是我们关心的 dlopen 返回
    }

    char path[BOX_SYSCALL_PENDING_PATH_SIZE] = {0};
    memcpy(path, g_pending_loads[index].path, sizeof(path));
    remove_pending_at(index);

    // 返回点是调用方 `bl dlopen` 之后那条指令，此刻 x0 就是 dlopen 的返回值。
    if ((void *)context->general.regs.x0 == NULL) {
        return;
    }

    // 先让同步观察者动手：它们要在「so 已被调用方拿到手、但还没被用」这
    // 一刻把自己那一侧的准备工作做完。这一步必须同步 —— crc 的 svc 站点插桩
    // 与 LSPlt 的 GOT 重提交都是靠这个时间窗成立的。
    dispatch_library_load_observers(path);

    // 框架自己的 svc 扫描**不在加载线程上做**：扫描要逐库解析 maps、按 64KB
    // 分块读内存、逐条 svc 命中走 DobbyInstrument，而这里的调用者是访客的
    // 启动主线程（`System.loadLibrary` / `android_dlopen_ext` 的返回点）。
    // 访客有十几个 so（libil2cpp 上百 MB）时，这些钱全部叠在启动的同步路径上。
    //
    // 交给后台 worker：它用 dl_iterate_phdr 轮询到库就绪再扫，而「就绪」在
    // 语义上早于调用方真正开始使用该 so，时序仍然成立。`0.7.86` 的真机日志
    // 就是这条形态（每条 `... is mapped, scanning it now` / `-> N svc site(s)
    // instrumented` 全在后台线程 TID 上，加载线程只打一条 `deferring the scan
    // to the background worker` 就返回）。
    enqueue_scan(path);
}

static void *resolve_symbol(const char *symbol) {
    if (symbol == NULL) {
        return NULL;
    }
    // 加载入口在导出表里：24 之前由 libdl.so 导出，之后并进 libc.so，两种都由
    // box_xdl_system_sym 覆盖。不能用 dlsym(RTLD_DEFAULT, ...) —— 它按**调用者**
    // 所属的命名空间查，而本库是 LD_PRELOAD 进来的，在 APEX / 独立命名空间的进程里
    // 拿到的是别人放的桩函数（下面 target_in_system_mapping 那条检查就是为它写的）。
    void *target = box_xdl_system_sym(symbol, NULL);
    if (target == NULL) {
        LOGW("syscall hook: unable to resolve %s (not exported by libc.so / libdl.so)",
             symbol);
    }
    return target;
}

typedef struct box_syscall_system_mapping_context {
    uintptr_t address;
    bool found;
} box_syscall_system_mapping_context_t;

static bool visit_system_mapping_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_system_mapping_context_t *ctx =
            (box_syscall_system_mapping_context_t *)context;
    if (ctx->address < entry->start || ctx->address >= entry->end) {
        return true;
    }
    ctx->found = true;
    // 允许系统库 / linker / libc；拒绝应用目录与框架自有目录。
    if (entry->path[0] == '/') {
        const bool system = box_syscall_is_system_library_path(entry->path);
        const bool app = box_syscall_is_app_so_path(entry->path);
        if (!system || app) {
            ctx->found = false;
        }
    } else {
        // 匿名映射：入口符号不该落在这里。
        ctx->found = false;
    }
    return false;
}

// 入口符号（dlopen / android_dlopen_ext）必须解析到系统 linker/libc 的映射
// 里。解析本身已经改走 box_xdl_system_sym（按库查 .dynsym，不经过调用者命名空间），
// 但这里仍然保留这道检查：虚拟化环境下访客可能**重定义**同名导出符号，而 xDL 是按
// 「已加载的库」找的，同名 so 出现多份时谁先被遍历到并不由我们控制。落点若不是系统
// 映射就直接放弃 —— 对 guest so 里的短函数下 16 字节 patch 会跨函数改写，SIGILL。
static bool target_in_system_mapping(uintptr_t address) {
    box_syscall_system_mapping_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.address = address;
    box_syscall_for_each_maps_entry(visit_system_mapping_entry, &ctx);
    return ctx.found;
}

static bool instrument_entry(void *target, const char *symbol,
                            dobby_instrument_callback_t handler) {
    if (target == NULL || symbol == NULL || handler == NULL) {
        return false;
    }

    const uintptr_t address = (uintptr_t)target;
    if (!target_in_system_mapping(address)) {
        LOGW("syscall hook: %s resolved to %p which is not inside a system "
             "library mapping; refusing to instrument (guest so hijack?)",
             symbol, target);
        return false;
    }

    return instrument_with_checks(target, handler, symbol, /*entry_symbol=*/true);
}

static int install_loader_watch(void) {
    // 幂等：已经装上的入口不再重复 patch（Dobby 会拒绝，日志也容易误导）。
    if (!g_dlopen_watched) {
        g_dlopen_watched =
                instrument_entry(resolve_symbol("dlopen"), "dlopen", on_dlopen_enter);
    }
    if (!g_android_dlopen_ext_watched) {
        g_android_dlopen_ext_watched = instrument_entry(
                resolve_symbol("android_dlopen_ext"), "android_dlopen_ext",
                on_android_dlopen_ext_enter);
    }

    const int installed = (g_dlopen_watched ? 1 : 0) + (g_android_dlopen_ext_watched ? 1 : 0);
    if (installed == 0) {
        LOGE("syscall hook: no loader entry was instrumented; "
             "application so files loaded through dlopen will not be scanned");
    }
    return installed;
}

void box_syscall_mark_intercepted(int syscall_number) {
    if (syscall_number < 0 || syscall_number >= BOX_SYSCALL_MASK_BITS) {
        return;
    }
    const uint64_t bit = (uint64_t)1 << (syscall_number % 64);
    atomic_fetch_or_explicit(&g_intercepted_syscalls[syscall_number / 64], bit,
                             memory_order_release);
}

bool box_syscall_is_intercepted(int syscall_number) {
    if (syscall_number < 0 || syscall_number >= BOX_SYSCALL_MASK_BITS) {
        return false;
    }
    const uint64_t bit = (uint64_t)1 << (syscall_number % 64);
    return (atomic_load_explicit(&g_intercepted_syscalls[syscall_number / 64],
                                 memory_order_acquire) &
            bit) != 0;
}

bool box_syscall_register_svc_observer(int syscall_number,
                                      box_syscall_svc_observer_t observer) {
    if (observer == NULL || syscall_number < 0) {
        return false;
    }

    pthread_mutex_lock(&g_svc_observer_mutex);
    const int count = atomic_load_explicit(&g_svc_observer_count, memory_order_relaxed);
    for (int i = 0; i < count; ++i) {
        if (g_svc_observers[i].syscall_number == syscall_number &&
            g_svc_observers[i].observer == observer) {
            // 幂等注册也要保证位图已收录（首次可能因表满而失败过）。
            box_syscall_mark_intercepted(syscall_number);
            pthread_mutex_unlock(&g_svc_observer_mutex);
            return true;
        }
    }
    if (count >= BOX_SYSCALL_MAX_SVC_OBSERVERS) {
        LOGW("syscall hook: svc observer table full (%d), syscall #%d not registered",
             BOX_SYSCALL_MAX_SVC_OBSERVERS, syscall_number);
        pthread_mutex_unlock(&g_svc_observer_mutex);
        return false;
    }

    g_svc_observers[count].syscall_number = syscall_number;
    g_svc_observers[count].observer = observer;
    // release：读侧先 acquire 计数，计数可见时表项一定已写完。
    atomic_store_explicit(&g_svc_observer_count, count + 1, memory_order_release);

    // 与旧实现一致：位图登记仍在观察者表锁内完成（mark 只做一次原子 OR，
    // 不取锁，因此不会与任何锁顺序冲突）。
    box_syscall_mark_intercepted(syscall_number);
    pthread_mutex_unlock(&g_svc_observer_mutex);
    return true;
}

void box_syscall_dispatch_svc_observers(int syscall_number, void *site,
                                       DobbyRegisterContext *context) {
    const int count = atomic_load_explicit(&g_svc_observer_count, memory_order_acquire);
    for (int i = 0; i < count; ++i) {
        const box_syscall_svc_observer_entry_t *entry = &g_svc_observers[i];
        if (entry->syscall_number != syscall_number || entry->observer == NULL) {
            continue;
        }
        entry->observer(site, context);
    }
}

bool box_syscall_register_library_load_observer(
        box_syscall_library_load_observer_t observer) {
    if (observer == NULL) {
        return false;
    }

    pthread_mutex_lock(&g_library_load_observer_mutex);
    const int count =
            atomic_load_explicit(&g_library_load_observer_count, memory_order_relaxed);
    for (int i = 0; i < count; ++i) {
        if (g_library_load_observers[i] == observer) {
            pthread_mutex_unlock(&g_library_load_observer_mutex);
            return true;  // 幂等注册
        }
    }
    if (count >= BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS) {
        LOGW("syscall hook: library load observer table full (%d), observer not registered",
             BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS);
        pthread_mutex_unlock(&g_library_load_observer_mutex);
        return false;
    }

    g_library_load_observers[count] = observer;
    // release：读侧先 acquire 计数，计数可见时表项一定已写完。
    atomic_store_explicit(&g_library_load_observer_count, count + 1, memory_order_release);
    pthread_mutex_unlock(&g_library_load_observer_mutex);
    return true;
}

int box_syscall_install_raw_syscall_hook(void) {
    int installed = 0;

    pthread_mutex_lock(&g_install_mutex);

    // 先登记扫描回调，再装加载入口观察点：dlopen 返回点随时可能触发
    // scan_after_load() / 后台线程，它们只从 g_visitor 取回调。
    atomic_store_explicit(&g_visitor, hook_syscall_site, memory_order_release);

    // 具体语义都在 syscall/hooks 里，这里只调用装配点（幂等）。
    box_syscall_install_hooks();

    if (g_hooks_installed) {
        installed = g_hooks_count;
        pthread_mutex_unlock(&g_install_mutex);
        return installed;
    }

    // 安装期间 Dobby 自己会改页属性、写代码，先挂起加载事件处理。
    //
    // C: 旧的 SuspendGuard 是作用域守卫，它的析构点（即 leave）在
    //    `g_hooks_installed = installed > 0;` 之后，所以这里也把这一句放进
    //    enter/leave 之间，保持挂起窗口与旧实现完全一致。
    suspend_guard_enter();
    // 加载入口只装观察点，不改写 dlopen 本身：bionic 的 caller_addr 不受影响。
    installed = install_loader_watch();
    g_hooks_installed = installed > 0;
    suspend_guard_leave();

    // 只有加载入口装上了才算「可用」：mprotect 装失败不影响应用 so 扫描，
    // 而加载入口装失败时允许下次再试。
    g_hooks_count = installed;

    pthread_mutex_unlock(&g_install_mutex);
    return installed;
}

// preload 阶段在后台线程补扫「已经加载好的应用 SO」。
//
// 必须异步：preload 是 `libvmpreload.so` 的构造函数，跑在宿主正同步等待的
// `:p0` 主线程上（`BProcessManager.initProcessL` → `ProviderCall.callSafely(...,
// "_VM_|_init_process_", ...)` 是同步 binder 调用，宿主这期间一直阻塞）。逐个库
// 扫可执行段 = 逐库两遍全量 `/proc/self/maps` 解析 + 按 64KB 分块 `process_vm_readv`
// + 每条 svc 命中的 `DobbyInstrument`，访客有十几个 so（其中 libil2cpp 上百 MB）时
// 这笔钱直接变成启动空窗。放到后台线程后，扫描与 Java 侧的 bind 并行，且真正需
// 要「so 加载完成」这个时刻的消费者（crc、LSPlt 重提交）走的是加载观察者那条同步
// 通路，不依赖这里的补扫。
static void *late_scan_thread(void *arg) {
    (void) arg;
    // 页面缓存是 thread_local 的，新线程里本来就是空的，不需要 reset。
    box_syscall_record_virtual_application_libraries(hook_syscall_site);
    return NULL;
}

static void spawn_late_scan(void) {
    pthread_t thread;
    // 不 join、不 detach 失败重试：线程活到进程结束或扫描结束，失败只降级为
    // 「已加载的 so 不在 preload 阶段补扫」，后续 dlopen 的库照旧按加载事件扫。
    if (pthread_create(&thread, NULL, late_scan_thread, NULL) != 0) {
        LOGW("syscall hook: unable to start the preload scan worker; "
             "already-loaded application SOs will not be scanned");
        return;
    }
    pthread_detach(thread);
}

void box_syscall_preload_init(void) {
    box_syscall_install_raw_syscall_hook();

    // 没有任何消费者登记时不必扫描：扫描只会在应用 SO 的代码段上白跑一遍，
    // 装出来的站点也永远不会被回调。
    if (!any_intercepted_syscall()) {
        return;
    }

    if (box_syscall_is_android_java_process()) {
        // 宿主在等这一次调用返回，绝不能在当前线程上扫。
        spawn_late_scan();
        return;
    }

    reset_patch_page_cache();
    box_syscall_scan_main_executable(hook_syscall_site);
}
