#include "hook_backend.h"

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "hook/bytehook/bytehook_backend.h"
#include "hook/dobby/dobby_backend.h"
#include "hook/lsplt/lsplt_backend.h"
#include "hook/shadowhook/shadowhook_backend.h"
#include "log.h"
#include "syscall/syscall_scan.h"

namespace box::hook {
namespace {

// 入口补丁记录：槽里存「地址 | 标记」。两种标记都意味着该地址不能再当原始实现发布。
// 函数入口至少 4 字节对齐，低 2 位用来放标记。
enum class EntryMark : uintptr_t {
    kNone = 0,
    kOurs = 1,
    kForeign = 2,
};

constexpr size_t kEntryCapacity = 1024;  // 2 的幂
constexpr size_t kEntryProbeLimit = 64;
constexpr uintptr_t kEntryAddressMask = ~static_cast<uintptr_t>(3);

std::atomic<uintptr_t> g_entries[kEntryCapacity];
// 单调：一旦有地址没能记住就 false，此后「不在表里」不能证明没改过。
std::atomic<bool> g_entry_record_complete{true};

size_t entry_slot(const void *target) noexcept {
    uintptr_t value = reinterpret_cast<uintptr_t>(target) >> 2;
    value ^= value >> 17;
    value *= 0x9e3779b97f4a7c15ULL;
    return static_cast<size_t>(value >> 40) & (kEntryCapacity - 1);
}

EntryMark entry_mark_of(uintptr_t slot_value, const void *target) noexcept {
    if (slot_value == 0 ||
        (slot_value & kEntryAddressMask) != reinterpret_cast<uintptr_t>(target)) {
        return EntryMark::kNone;
    }
    return static_cast<EntryMark>(slot_value & ~kEntryAddressMask);
}

EntryMark lookup_entry(const void *target) noexcept {
    const size_t base = entry_slot(target);
    for (size_t probe = 0; probe < kEntryProbeLimit; ++probe) {
        const uintptr_t value =
                g_entries[(base + probe) & (kEntryCapacity - 1)].load(
                        std::memory_order_acquire);
        if (value == 0) {
            return EntryMark::kNone;
        }
        const EntryMark mark = entry_mark_of(value, target);
        if (mark != EntryMark::kNone) {
            return mark;
        }
    }
    return EntryMark::kNone;
}

void record_entry(const void *target, EntryMark mark) noexcept {
    const uintptr_t address = reinterpret_cast<uintptr_t>(target);
    const size_t base = entry_slot(target);
    for (size_t probe = 0; probe < kEntryProbeLimit; ++probe) {
        std::atomic<uintptr_t> &slot = g_entries[(base + probe) & (kEntryCapacity - 1)];
        uintptr_t expected = slot.load(std::memory_order_acquire);
        for (;;) {
            const EntryMark existing = entry_mark_of(expected, target);
            if (existing == EntryMark::kOurs || existing == mark) {
                return;  // kOurs 不被 kForeign 覆盖
            }
            if (expected != 0 && existing == EntryMark::kNone) {
                break;  // 槽被别的地址占了
            }
            if (slot.compare_exchange_weak(expected,
                                           address | static_cast<uintptr_t>(mark),
                                           std::memory_order_acq_rel)) {
                return;
            }
        }
    }
    g_entry_record_complete.store(false, std::memory_order_release);
}

bool target_may_be_rewritten(const void *target) noexcept {
    return lookup_entry(target) != EntryMark::kNone ||
           !g_entry_record_complete.load(std::memory_order_acquire);
}

// 调用方必须已持有 PatchGuard：capture → 补丁 → restore 必须整体串行。
InlineOutcome patch_inline_entry(const HookInstall &request) noexcept {
    InlineOutcome outcome = InlineOutcome::kFailed;

    if constexpr (config::kInlineFramework == config::InlineFramework::kShadowhook) {
        // ShadowHook 把入口页改成 rwxp 且从不还原：按 16 字节（补丁上限，最多跨 2 页）
        // 算范围，成败都要按原权限改回去。
        box::syscall_hook::CodePageProtection pages[2] = {};
        const size_t page_count = box::syscall_hook::capture_code_pages(
                reinterpret_cast<uintptr_t>(request.target), 16, pages, 2);

        if (shadowhook_prepare()) {
            outcome = shadowhook_install(request);
        }
        if (page_count != 0) {
            box::syscall_hook::restore_code_pages_strict(pages, page_count);
        }
    } else if constexpr (config::kInlineFramework == config::InlineFramework::kDobby) {
        outcome = dobby_install(request);
    }

    if (outcome == InlineOutcome::kInstalled) {
        record_entry(request.target, EntryMark::kOurs);
    } else if (outcome == InlineOutcome::kHookedByOther) {
        record_entry(request.target, EntryMark::kForeign);
    }
    return outcome;
}

InlineOutcome patch_inline_once(const HookInstall &request) noexcept {
    switch (lookup_entry(request.target)) {
        case EntryMark::kOurs:
            return InlineOutcome::kAlreadyHooked;
        case EntryMark::kForeign:
            return InlineOutcome::kHookedByOther;
        case EntryMark::kNone:
            break;
    }

    // 锁只包 inline 腿：它是唯一改写代码页权限的腿。
    box::syscall_hook::PatchGuard guard;

    // 拿到锁后必须重查：并发线程可能刚在锁内补过同一入口，再补会写坏 trampoline。
    switch (lookup_entry(request.target)) {
        case EntryMark::kOurs:
            return InlineOutcome::kAlreadyHooked;
        case EntryMark::kForeign:
            return InlineOutcome::kHookedByOther;
        case EntryMark::kNone:
            break;
    }
    return patch_inline_entry(request);
}

// kHookedByOther 不算成功：替换实现根本不会被执行，调用方必须保留保底路径。
bool install_inline_leg(const HookInstall &request) noexcept {
    const InlineOutcome outcome = patch_inline_once(request);
    return outcome == InlineOutcome::kInstalled ||
           outcome == InlineOutcome::kAlreadyHooked;
}

// 登记成功即等价于「已加载 ELF 的 GOT 改过、之后加载的由后端自己补」。
bool install_plt_leg(const HookInstall &request) noexcept {
    HookInstall plt_request = request;
    if (target_may_be_rewritten(request.target)) {
        // 入口已跳到替换实现：再发布 dlsym 地址，转发就跳回自己。
        plt_request.publish = nullptr;
    }

    bool registered = false;
    if constexpr (config::kPltFramework == config::PltFramework::kBytehook) {
        bytehook_install(plt_request, &registered);
    } else if constexpr (config::kPltFramework == config::PltFramework::kLsplt) {
        (void) lsplt_install(plt_request, &registered);
    }
    return registered;
}

}  // namespace

void log_backend_config() noexcept {
    LOGI("hook backend: inline=%s plt=%s", inline_backend_name(), plt_backend_name());
    if constexpr (!uses_inline_hook()) {
        LOGE("hook backend: kInlineFramework is kNone; no hook can be installed");
    }
}

bool prepare() noexcept {
    if constexpr (config::kInlineFramework == config::InlineFramework::kShadowhook) {
        if (!shadowhook_prepare()) {
            LOGE("hook backend: shadowhook (inline) is unavailable");
        }
    }
    if constexpr (config::kPltFramework == config::PltFramework::kBytehook) {
        return bytehook_prepare();
    } else if constexpr (config::kPltFramework == config::PltFramework::kLsplt) {
        return lsplt_prepare();
    }
    return true;
}

bool install(const HookInstall &request) noexcept {
    if (request.replacement == nullptr || request.symbol == nullptr) {
        LOGE("hook: invalid request (symbol=%s)",
             request.symbol != nullptr ? request.symbol : "?");
        return false;
    }
    if (request.target == nullptr) {
        LOGE("hook %s: symbol not found", request.symbol);
        return false;
    }
    if constexpr (!uses_inline_hook()) {
        return false;
    }

    if (request.force_inline) {
        return install_inline_leg(request);
    }

    // PLT 优先且不与 inline 叠加：PLT 登记任务即报成功，再补 inline 会重复拦截。
    if constexpr (uses_plt_hook()) {
        if (install_plt_leg(request)) {
            return true;
        }
    }
    return install_inline_leg(request);
}

}  // namespace box::hook
