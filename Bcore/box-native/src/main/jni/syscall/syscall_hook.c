/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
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
#include "hook/hook.h"

#define BOX_SYSCALL_INSTRUMENT_PATCH_SIZE 16u
#define BOX_SYSCALL_MAX_PATCHED_PAGES 2
#define BOX_SYSCALL_PATCH_PAGE_CACHE_SIZE 16
#define BOX_SYSCALL_SKIP_LOG_BUDGET 8
#define BOX_SYSCALL_PENDING_PATH_SIZE 512
#define BOX_SYSCALL_SCAN_QUEUE_SIZE 8
#define BOX_SYSCALL_SCAN_POLL_INTERVAL_US 2000
#define BOX_SYSCALL_SCAN_POLL_ATTEMPTS 2500
#define BOX_SYSCALL_MASK_WORDS (BOX_SYSCALL_MASK_BITS / 64)

static _Atomic uint64_t g_intercepted_syscalls[BOX_SYSCALL_MASK_WORDS] = {0};

typedef struct box_syscall_svc_observer_entry {
    int syscall_number;
    box_syscall_svc_observer_t observer;
} box_syscall_svc_observer_entry_t;

static box_syscall_svc_observer_entry_t g_svc_observers[BOX_SYSCALL_MAX_SVC_OBSERVERS];
static _Atomic int g_svc_observer_count = 0;
static pthread_mutex_t g_svc_observer_mutex = PTHREAD_MUTEX_INITIALIZER;

static box_syscall_library_load_observer_t
        g_library_load_observers[BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS] = {NULL};
static _Atomic int g_library_load_observer_count = 0;
static pthread_mutex_t g_library_load_observer_mutex = PTHREAD_MUTEX_INITIALIZER;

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

static bool load_tracking_needed(void) {
    return any_intercepted_syscall() || any_library_load_observer();
}

static pthread_mutex_t g_hook_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_install_mutex = PTHREAD_MUTEX_INITIALIZER;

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

#define BOX_SYSCALL_PTR_SET_EXISTS 0
#define BOX_SYSCALL_PTR_SET_INSERTED 1
#define BOX_SYSCALL_PTR_SET_FAILED (-1)

static int ptr_set_insert(box_syscall_ptr_set_t *set, void *item) {
    if (ptr_set_index_of(set, item) != SIZE_MAX) {
        return BOX_SYSCALL_PTR_SET_EXISTS;
    }
    if (set->count >= set->capacity) {
        const size_t next = set->capacity == 0 ? 32 : set->capacity * 2;
        if (next < set->capacity || next > SIZE_MAX / sizeof(void *)) {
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

static _Atomic(box_syscall_site_visitor_t) g_visitor = NULL;

static bool g_dlopen_watched = false;
static bool g_android_dlopen_ext_watched = false;

static void on_syscall_instruction(void *address, DobbyRegisterContext *context);

static bool suspended(void) {
    return atomic_load_explicit(&g_suspend_depth, memory_order_acquire) > 0;
}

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
            return g_patch_page_cache_ok[i];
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
        if (insert_outcome == BOX_SYSCALL_PTR_SET_EXISTS) {
            return true;
        }
        LOGW("syscall hook: out of memory while registering %s at %p", what, target);
        return false;
    }

    box_syscall_memory_range_state_t window;
    memset(&window, 0, sizeof(window));
    if (!box_syscall_query_memory_range(address, BOX_SYSCALL_INSTRUMENT_PATCH_SIZE, &window) ||
        !window.fully_mapped || !window.all_executable || !window.all_readable) {
        goto done;
    }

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

    if (!page_patchable_cached(address)) {
        goto done;
    }

    have_before =
            box_syscall_read_self_memory(address, &before, sizeof(before)) == sizeof(before);
    page_count = box_syscall_capture_code_pages(address, BOX_SYSCALL_INSTRUMENT_PATCH_SIZE,
                                                pages, BOX_SYSCALL_MAX_PATCHED_PAGES);

    int result = RT_FAILED;
    box_syscall_patch_guard_enter(&guard);
    result = DobbyInstrument(target, handler);
    box_syscall_patch_guard_leave(&guard);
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
    if (syscall_number < 0) {
        return true;
    }
    if (!box_syscall_is_intercepted(syscall_number)) {
        return true;
    }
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
    if (!box_syscall_is_intercepted(syscall_number)) {
        return;
    }

    if (syscall_number == (int)__NR_mprotect) {
        box_syscall_on_mprotect(address, context);
    }

    box_syscall_dispatch_svc_observers(syscall_number, address, context);
}

static pthread_mutex_t g_scan_queue_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_scan_queue_cv = PTHREAD_COND_INITIALIZER;
static char g_scan_queue[BOX_SYSCALL_SCAN_QUEUE_SIZE][BOX_SYSCALL_PENDING_PATH_SIZE];
static int g_scan_queue_count = 0;
static bool g_scan_worker_started = false;

static int scan_library_when_linked(const char *wanted_path) {
    if (wanted_path == NULL || wanted_path[0] == '\0') {
        return 0;
    }
    if (!box_syscall_is_library_linked(wanted_path)) {
        return -1;
    }

    const box_syscall_site_visitor_t visitor =
            atomic_load_explicit(&g_visitor, memory_order_acquire);
    if (visitor == NULL || !any_intercepted_syscall()) {
        return 0;
    }
    return box_syscall_scan_loaded_library(wanted_path, visitor);
}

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

        reset_patch_page_cache();
        int scanned = -1;
        for (int i = 0; i < BOX_SYSCALL_SCAN_POLL_ATTEMPTS; ++i) {
            if (suspended()) {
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
        pthread_cond_signal(&g_scan_queue_cv);
        pthread_mutex_unlock(&g_scan_queue_mutex);
        return;
    }
    g_scan_worker_started = true;
    pthread_mutex_unlock(&g_scan_queue_mutex);

    pthread_t thread;
    if (pthread_create(&thread, NULL, scan_worker_thread, NULL) != 0) {
        pthread_mutex_lock(&g_scan_queue_mutex);
        g_scan_worker_started = false;
        pthread_mutex_unlock(&g_scan_queue_mutex);
        LOGW("syscall scan: unable to start the background scan worker");
        return;
    }
    pthread_detach(thread);
}

static bool should_track_loader_load(const char *filename) {
    return filename != NULL && filename[0] == '/' &&
           box_syscall_is_worth_scanning(filename);
}

typedef void *(*box_syscall_loader_dlopen_fn)(const char *, int, const void *);
typedef void *(*box_syscall_loader_android_dlopen_ext_fn)(const char *, int, const void *,
                                                          const void *);

static box_hook_slot_t g_dlopen_original = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_android_dlopen_ext_original = BOX_HOOK_SLOT_INIT;

static void after_loader_load(const char *kind, const char *filename, void *handle) {
    (void)kind;
    if (handle == NULL || suspended() || !load_tracking_needed() ||
        !should_track_loader_load(filename)) {
        return;
    }
    dispatch_library_load_observers(filename);
    enqueue_scan(filename);
}

static void *wait_loader_original(box_hook_slot_t *slot) {
    for (int i = 0; i < 100000; ++i) {
        void *original = box_hook_slot_get(slot);
        if (original != NULL) {
            return original;
        }
        sched_yield();
    }
    return NULL;
}

static void *hooked_loader_dlopen(const char *filename, int flags, const void *caller_addr) {
    box_syscall_loader_dlopen_fn original =
            (box_syscall_loader_dlopen_fn) wait_loader_original(&g_dlopen_original);
    if (original == NULL) {
        LOGW("syscall hook: __loader_dlopen hook entered before the original was published");
        return NULL;
    }
    void *handle = original(filename, flags, caller_addr);
    after_loader_load("__loader_dlopen", filename, handle);
    return handle;
}

static void *hooked_loader_android_dlopen_ext(const char *filename, int flags,
                                              const void *extinfo,
                                              const void *caller_addr) {
    box_syscall_loader_android_dlopen_ext_fn original =
            (box_syscall_loader_android_dlopen_ext_fn) wait_loader_original(
                    &g_android_dlopen_ext_original);
    if (original == NULL) {
        LOGW("syscall hook: __loader_android_dlopen_ext hook entered before the original "
             "was published");
        return NULL;
    }
    void *handle = original(filename, flags, extinfo, caller_addr);
    after_loader_load("__loader_android_dlopen_ext", filename, handle);
    return handle;
}

static void *resolve_linker_symbol(const char *symbol) {
    if (symbol == NULL) {
        return NULL;
    }
    void *target = box_xdl_linker_sym(symbol, NULL);
    if (target == NULL) {
        LOGW("syscall hook: unable to resolve %s from the linker", symbol);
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
    if (entry->path[0] == '/') {
        const bool system = box_syscall_is_system_library_path(entry->path);
        const bool app = box_syscall_is_app_so_path(entry->path);
        if (!system || app) {
            ctx->found = false;
        }
    } else {
        ctx->found = false;
    }
    return false;
}

static bool target_in_system_mapping(uintptr_t address) {
    box_syscall_system_mapping_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.address = address;
    box_syscall_for_each_maps_entry(visit_system_mapping_entry, &ctx);
    return ctx.found;
}

static bool install_loader_function_hook(const char *symbol, const char *kind,
                                        dobby_dummy_func_t replacement, box_hook_slot_t *slot,
                                        bool *watched) {
    if (*watched) {
        return true;
    }
    void *target = resolve_linker_symbol(symbol);
    if (target == NULL) {
        return false;
    }
    if (!target_in_system_mapping((uintptr_t) target)) {
        LOGW("syscall hook: %s resolved to %p which is not inside a system "
             "library mapping; refusing to hook (guest so hijack?)",
             symbol, target);
        return false;
    }

    const box_hook_install_t request = {
            .symbol = symbol,
            .callee = NULL,
            .target = target,
            .replacement = replacement,
            .publish = &box_hook_publish_to_slot,
            .context = slot,
            .force_inline = true,
    };
    if (!box_hook_install_request(&request)) {
        LOGW("syscall hook: failed to hook %s (%s); observation disabled", symbol, kind);
        return false;
    }
    if (!box_hook_slot_available(slot)) {
        LOGW("syscall hook: %s hooked but the original was not published", symbol);
        return false;
    }
    LOGI("syscall hook: hooked loader %s at %p (function replacement)", symbol, target);
    *watched = true;
    return true;
}

static int install_loader_watch(void) {
    if (!g_dlopen_watched) {
        install_loader_function_hook("__loader_dlopen", "dlopen",
                                     (dobby_dummy_func_t) &hooked_loader_dlopen,
                                     &g_dlopen_original, &g_dlopen_watched);
    }
    if (!g_android_dlopen_ext_watched) {
        install_loader_function_hook("__loader_android_dlopen_ext",
                                     "android_dlopen_ext",
                                     (dobby_dummy_func_t) &hooked_loader_android_dlopen_ext,
                                     &g_android_dlopen_ext_original,
                                     &g_android_dlopen_ext_watched);
    }

    const int installed = (g_dlopen_watched ? 1 : 0) + (g_android_dlopen_ext_watched ? 1 : 0);
    if (installed == 0) {
        LOGE("syscall hook: no loader entry was hooked; "
             "application so files loaded through dlopen will not be discovered");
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
    if (observer == NULL || syscall_number < 0 || syscall_number >= BOX_SYSCALL_MASK_BITS) {
        return false;
    }

    pthread_mutex_lock(&g_svc_observer_mutex);
    const int count = atomic_load_explicit(&g_svc_observer_count, memory_order_relaxed);
    for (int i = 0; i < count; ++i) {
        if (g_svc_observers[i].syscall_number == syscall_number &&
            g_svc_observers[i].observer == observer) {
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
    atomic_store_explicit(&g_svc_observer_count, count + 1, memory_order_release);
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
            return true;
        }
    }
    if (count >= BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS) {
        LOGW("syscall hook: library load observer table full (%d), observer not registered",
             BOX_SYSCALL_MAX_LIBRARY_LOAD_OBSERVERS);
        pthread_mutex_unlock(&g_library_load_observer_mutex);
        return false;
    }

    g_library_load_observers[count] = observer;
    atomic_store_explicit(&g_library_load_observer_count, count + 1, memory_order_release);
    pthread_mutex_unlock(&g_library_load_observer_mutex);
    return true;
}

int box_syscall_install_raw_syscall_hook(void) {
    pthread_mutex_lock(&g_install_mutex);

    atomic_store_explicit(&g_visitor, hook_syscall_site, memory_order_release);
    box_syscall_install_hooks();

    if (g_dlopen_watched && g_android_dlopen_ext_watched) {
        const int installed = (g_dlopen_watched ? 1 : 0) +
                              (g_android_dlopen_ext_watched ? 1 : 0);
        pthread_mutex_unlock(&g_install_mutex);
        return installed;
    }

    suspend_guard_enter();
    const int installed = install_loader_watch();
    suspend_guard_leave();

    pthread_mutex_unlock(&g_install_mutex);
    return installed;
}

static void *late_scan_thread(void *arg) {
    (void) arg;
    reset_patch_page_cache();
    box_syscall_record_virtual_application_libraries(hook_syscall_site);
    return NULL;
}

static void spawn_late_scan(void) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, late_scan_thread, NULL) != 0) {
        LOGW("syscall hook: unable to start the preload scan worker; "
             "already-loaded application SOs will not be scanned");
        return;
    }
    pthread_detach(thread);
}

void box_syscall_preload_init(void) {
    box_syscall_install_raw_syscall_hook();

    if (!any_intercepted_syscall()) {
        return;
    }

    if (box_syscall_is_android_java_process()) {
        spawn_late_scan();
        return;
    }

    reset_patch_page_cache();
    box_syscall_scan_main_executable(hook_syscall_site);
}
