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
#include "hook/hook.h"

#include <stdint.h>
#include <string.h>

#include "hook/backends.h"
#include "log.h"
#include "syscall/syscall.h"

#define BOX_HOOK_ENTRY_MARK_NONE 0
#define BOX_HOOK_ENTRY_MARK_OURS 1
#define BOX_HOOK_ENTRY_MARK_FOREIGN 2

#define BOX_HOOK_ENTRY_CAPACITY 1024
#define BOX_HOOK_ENTRY_PROBE_LIMIT 64
#define ENTRY_ADDRESS_MASK (~(uintptr_t) 3)

static _Atomic(uintptr_t) g_entries[BOX_HOOK_ENTRY_CAPACITY];
static _Atomic(bool) g_entry_record_complete = true;
static _Atomic(uint64_t) g_install_generation = 0;

static size_t entry_slot(const void *target) {
    uintptr_t value = (uintptr_t) target >> 2;
    value ^= value >> 17;
    value *= 0x9e3779b97f4a7c15ULL;
    return (size_t) (value >> 40) & (BOX_HOOK_ENTRY_CAPACITY - 1);
}

static int entry_mark_of(uintptr_t slot_value, const void *target) {
    if (slot_value == 0 || (slot_value & ENTRY_ADDRESS_MASK) != (uintptr_t) target) {
        return BOX_HOOK_ENTRY_MARK_NONE;
    }
    return (int) (slot_value & ~ENTRY_ADDRESS_MASK);
}

static int lookup_entry(const void *target) {
    const size_t base = entry_slot(target);
    for (size_t probe = 0; probe < BOX_HOOK_ENTRY_PROBE_LIMIT; ++probe) {
        const uintptr_t value =
                atomic_load_explicit(&g_entries[(base + probe) & (BOX_HOOK_ENTRY_CAPACITY - 1)],
                                     memory_order_acquire);
        if (value == 0) {
            return BOX_HOOK_ENTRY_MARK_NONE;
        }
        const int mark = entry_mark_of(value, target);
        if (mark != BOX_HOOK_ENTRY_MARK_NONE) {
            return mark;
        }
    }
    return BOX_HOOK_ENTRY_MARK_NONE;
}

static void record_entry(const void *target, int mark) {
    const uintptr_t address = (uintptr_t) target;
    const size_t base = entry_slot(target);
    for (size_t probe = 0; probe < BOX_HOOK_ENTRY_PROBE_LIMIT; ++probe) {
        _Atomic(uintptr_t) *slot =
                &g_entries[(base + probe) & (BOX_HOOK_ENTRY_CAPACITY - 1)];
        uintptr_t expected = atomic_load_explicit(slot, memory_order_acquire);
        for (;;) {
            const int existing = entry_mark_of(expected, target);
            if (existing == BOX_HOOK_ENTRY_MARK_OURS || existing == mark) {
                return;
            }
            if (expected != 0 && existing == BOX_HOOK_ENTRY_MARK_NONE) {
                break;
            }
            if (atomic_compare_exchange_weak_explicit(slot, &expected,
                                                      address | (uintptr_t) mark,
                                                      memory_order_acq_rel,
                                                      memory_order_acquire)) {
                return;
            }
        }
    }
    atomic_store_explicit(&g_entry_record_complete, false, memory_order_release);
}

static bool target_may_be_rewritten(const void *target) {
    return lookup_entry(target) != BOX_HOOK_ENTRY_MARK_NONE ||
           !atomic_load_explicit(&g_entry_record_complete, memory_order_acquire);
}

static box_hook_inline_outcome_t patch_inline_entry(const box_hook_install_t *request) {
    box_hook_inline_outcome_t outcome = BOX_HOOK_INLINE_FAILED;

#if BOX_HOOK_INLINE_FRAMEWORK == BOX_HOOK_INLINE_SHADOWHOOK
    {
        box_syscall_code_page_protection_t pages[2];
        const size_t page_size = box_syscall_page_size_bytes();
        const uintptr_t address = (uintptr_t) request->target;
        size_t expected_pages = 0;
        if (page_size >= 16 && (page_size & (page_size - 1)) == 0 &&
            address <= UINTPTR_MAX - 15) {
            const uintptr_t offset = address & (page_size - 1);
            expected_pages = (offset + 15) >= page_size ? 2 : 1;
        }
        if (expected_pages == 0 || expected_pages > 2) {
            return BOX_HOOK_INLINE_FAILED;
        }
        const size_t page_count =
                box_syscall_capture_code_pages(address, 16, pages, 2);
        if (page_count != expected_pages) {
            LOGE("hook inline: unable to capture code page protection at %p", request->target);
            return BOX_HOOK_INLINE_FAILED;
        }
        if (box_hook_shadowhook_prepare()) {
            outcome = box_hook_shadowhook_install(request);
        }
        box_syscall_restore_code_pages_strict(pages, page_count);
    }
#elif BOX_HOOK_INLINE_FRAMEWORK == BOX_HOOK_INLINE_DOBBY
    outcome = box_hook_dobby_install(request);
#endif

    if (outcome == BOX_HOOK_INLINE_INSTALLED) {
        record_entry(request->target, BOX_HOOK_ENTRY_MARK_OURS);
    } else if (outcome == BOX_HOOK_INLINE_HOOKED_BY_OTHER) {
        record_entry(request->target, BOX_HOOK_ENTRY_MARK_FOREIGN);
    }
    return outcome;
}

static box_hook_inline_outcome_t patch_inline_once(const box_hook_install_t *request) {
    box_syscall_patch_guard_t guard;

    switch (lookup_entry(request->target)) {
        case BOX_HOOK_ENTRY_MARK_OURS:
            return BOX_HOOK_INLINE_ALREADY_HOOKED;
        case BOX_HOOK_ENTRY_MARK_FOREIGN:
            return BOX_HOOK_INLINE_HOOKED_BY_OTHER;
        default:
            break;
    }

    box_syscall_patch_guard_enter(&guard);
    switch (lookup_entry(request->target)) {
        case BOX_HOOK_ENTRY_MARK_OURS:
            box_syscall_patch_guard_leave(&guard);
            return BOX_HOOK_INLINE_ALREADY_HOOKED;
        case BOX_HOOK_ENTRY_MARK_FOREIGN:
            box_syscall_patch_guard_leave(&guard);
            return BOX_HOOK_INLINE_HOOKED_BY_OTHER;
        default:
            break;
    }
    {
        const box_hook_inline_outcome_t outcome = patch_inline_entry(request);
        box_syscall_patch_guard_leave(&guard);
        return outcome;
    }
}

static bool install_inline_leg(const box_hook_install_t *request) {
    const box_hook_inline_outcome_t outcome = patch_inline_once(request);
    return outcome == BOX_HOOK_INLINE_INSTALLED ||
           outcome == BOX_HOOK_INLINE_ALREADY_HOOKED;
}

static bool install_plt_leg(const box_hook_install_t *request) {
    box_hook_install_t plt_request = *request;
    if (target_may_be_rewritten(request->target)) {
        plt_request.publish = NULL;
    }

    bool registered = false;
#if BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_BYTEHOOK
    box_hook_bytehook_install(&plt_request, &registered);
#elif BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_LSPLT
    box_hook_lsplt_install(&plt_request, &registered);
#endif
    return registered;
}

bool box_hook_uses_inline(void) {
    return BOX_HOOK_INLINE_FRAMEWORK != BOX_HOOK_INLINE_NONE;
}

bool box_hook_uses_plt(void) {
    return BOX_HOOK_PLT_FRAMEWORK != BOX_HOOK_PLT_NONE;
}

const char *box_hook_inline_backend_name(void) {
#if BOX_HOOK_INLINE_FRAMEWORK == BOX_HOOK_INLINE_DOBBY
    return "dobby";
#elif BOX_HOOK_INLINE_FRAMEWORK == BOX_HOOK_INLINE_SHADOWHOOK
    return "shadowhook";
#else
    return "none";
#endif
}

const char *box_hook_plt_backend_name(void) {
#if BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_BYTEHOOK
    return "bytehook";
#elif BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_LSPLT
    return "lsplt";
#else
    return "none";
#endif
}

void box_hook_log_config(void) {
    LOGI("hook backend: inline=%s plt=%s", box_hook_inline_backend_name(),
         box_hook_plt_backend_name());
    if (!box_hook_uses_inline() && !box_hook_uses_plt()) {
        LOGE("hook backend: no inline or PLT backend is enabled");
    }
}

bool box_hook_prepare(void) {
#if BOX_HOOK_INLINE_FRAMEWORK == BOX_HOOK_INLINE_SHADOWHOOK
    if (!box_hook_shadowhook_prepare()) {
        LOGE("hook backend: shadowhook (inline) is unavailable");
    }
#endif
#if BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_BYTEHOOK
    return box_hook_bytehook_prepare();
#elif BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_LSPLT
    return box_hook_lsplt_prepare();
#else
    return true;
#endif
}

bool box_hook_install_request(const box_hook_install_t *request) {
    if (request == NULL) {
        return false;
    }
    if (request->replacement == NULL || request->symbol == NULL) {
        LOGE("hook: invalid request (symbol=%s)",
             request->symbol != NULL ? request->symbol : "?");
        return false;
    }
    if (request->target == NULL) {
        LOGE("hook %s: symbol not found", request->symbol);
        return false;
    }
    if (request->target == (void *) request->replacement) {
        LOGE("hook %s: refusing to hook a target onto itself", request->symbol);
        return false;
    }

    if (request->force_inline) {
        const bool installed = box_hook_uses_inline() && install_inline_leg(request);
        if (installed) {
            atomic_fetch_add_explicit(&g_install_generation, 1, memory_order_release);
        }
        return installed;
    }

    if (box_hook_uses_plt()) {
        if (install_plt_leg(request)) {
            atomic_fetch_add_explicit(&g_install_generation, 1, memory_order_release);
            return true;
        }
    }
    const bool installed = box_hook_uses_inline() && install_inline_leg(request);
    if (installed) {
        atomic_fetch_add_explicit(&g_install_generation, 1, memory_order_release);
    }
    return installed;
}

uint64_t box_hook_install_generation(void) {
    return atomic_load_explicit(&g_install_generation, memory_order_acquire);
}

void box_hook_batch_begin(void) {
#if BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_LSPLT
    box_hook_lsplt_batch_begin();
#endif
}

void box_hook_batch_end(void) {
#if BOX_HOOK_PLT_FRAMEWORK == BOX_HOOK_PLT_LSPLT
    box_hook_lsplt_batch_end();
#endif
}

void *box_hook_slot_get(const box_hook_slot_t *slot) {
    return atomic_load_explicit(&slot->fn, memory_order_acquire);
}

void *box_hook_slot_get2(const box_hook_slot_t *first, const box_hook_slot_t *second) {
    void *value = atomic_load_explicit(&first->fn, memory_order_acquire);
    return value != NULL ? value : atomic_load_explicit(&second->fn, memory_order_acquire);
}

void box_hook_slot_publish(box_hook_slot_t *slot, void *fn) {
    if (slot == NULL || fn == NULL) {
        return;
    }
    void *expected = NULL;
    atomic_compare_exchange_strong_explicit(&slot->fn, &expected, fn, memory_order_acq_rel,
                                            memory_order_acquire);
}

bool box_hook_slot_available(const box_hook_slot_t *slot) {
    return atomic_load_explicit(&slot->fn, memory_order_acquire) != NULL;
}

void box_hook_publish_to_slot(dobby_dummy_func_t original, void *context) {
    box_hook_slot_t *slot = (box_hook_slot_t *) context;
    if (slot != NULL) {
        box_hook_slot_publish(slot, (void *) original);
    }
}

bool box_hook_once_begin(box_hook_once_t *once) {
    int expected = BOX_HOOK_ONCE_IDLE;
    return atomic_compare_exchange_strong_explicit(&once->state, &expected,
                                                   BOX_HOOK_ONCE_INSTALLING,
                                                   memory_order_acq_rel,
                                                   memory_order_acquire);
}

void box_hook_once_finish(box_hook_once_t *once) {
    atomic_store_explicit(&once->state, BOX_HOOK_ONCE_DONE, memory_order_release);
}

bool box_hook_once_done(const box_hook_once_t *once) {
    return atomic_load_explicit(&once->state, memory_order_acquire) == BOX_HOOK_ONCE_DONE;
}

box_hook_spec_t box_hook_make_spec(const char *symbol, dobby_dummy_func_t replacement,
                                   box_hook_slot_t *slot, bool force_inline) {
    box_hook_spec_t spec;
    spec.symbol = symbol;
    spec.publish = &box_hook_publish_to_slot;
    spec.replacement = replacement;
    spec.context = slot;
    spec.force_inline = force_inline;
    return spec;
}
