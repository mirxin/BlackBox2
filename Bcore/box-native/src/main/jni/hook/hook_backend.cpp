#include "hook/hook.h"

#include <stdint.h>

#include "hook/backends.h"
#include "log.h"
#include "syscall/syscall.h"

namespace box {
namespace {

// 入口改写记录。槽里存「地址 | 标记」，低 2 位空闲（入口至少 4 字节对齐）；两种标记
// 都表示不能再当原始实现发布。
constexpr int kMarkNone = 0;
constexpr int kMarkOurs = 1;
constexpr int kMarkForeign = 2;

constexpr size_t kEntryCapacity = 1024;  // 2 的幂
constexpr size_t kEntryProbeLimit = 64;
constexpr uintptr_t kEntryAddressMask = ~static_cast<uintptr_t>(3);

std::atomic<uintptr_t> g_entries[kEntryCapacity];
// 单调：一旦有地址没记住就 false，此后「不在表里」不能证明没改过。
std::atomic<bool> g_entry_record_complete{true};

size_t entry_slot(const void *target) noexcept {
    uintptr_t value = reinterpret_cast<uintptr_t>(target) >> 2;
    value ^= value >> 17;
    value *= 0x9e3779b97f4a7c15ULL;
    return static_cast<size_t>(value >> 40) & (kEntryCapacity - 1);
}

int entry_mark_of(uintptr_t slot_value, const void *target) noexcept {
    if (slot_value == 0 ||
        (slot_value & kEntryAddressMask) != reinterpret_cast<uintptr_t>(target)) {
        return kMarkNone;
    }
    return static_cast<int>(slot_value & ~kEntryAddressMask);
}

int lookup_entry(const void *target) noexcept {
    const size_t base = entry_slot(target);
    for (size_t probe = 0; probe < kEntryProbeLimit; ++probe) {
        const uintptr_t value =
                g_entries[(base + probe) & (kEntryCapacity - 1)].load(
                        std::memory_order_acquire);
        if (value == 0) {
            return kMarkNone;
        }
        const int mark = entry_mark_of(value, target);
        if (mark != kMarkNone) {
            return mark;
        }
    }
    return kMarkNone;
}

void record_entry(const void *target, int mark) noexcept {
    const uintptr_t address = reinterpret_cast<uintptr_t>(target);
    const size_t base = entry_slot(target);
    for (size_t probe = 0; probe < kEntryProbeLimit; ++probe) {
        std::atomic<uintptr_t> &slot = g_entries[(base + probe) & (kEntryCapacity - 1)];
        uintptr_t expected = slot.load(std::memory_order_acquire);
        for (;;) {
            const int existing = entry_mark_of(expected, target);
            if (existing == kMarkOurs || existing == mark) {
                return;  // kOurs 不被 kMarkForeign 覆盖
            }
            if (expected != 0 && existing == kMarkNone) {
                break;  // 槽被别的地址占了
            }
            if (slot.compare_exchange_weak(
                        expected, address | static_cast<uintptr_t>(mark),
                        std::memory_order_acq_rel)) {
                return;
            }
        }
    }
    g_entry_record_complete.store(false, std::memory_order_release);
}

bool target_may_be_rewritten(const void *target) noexcept {
    return lookup_entry(target) != kMarkNone ||
           !g_entry_record_complete.load(std::memory_order_acquire);
}

Hook::InlineOutcome patch_inline_entry(const Hook::Install &request) noexcept {
    Hook::InlineOutcome outcome = Hook::InlineOutcome::kFailed;

    if constexpr (Hook::kInlineFramework == Hook::InlineFramework::kShadowhook) {
        // ShadowHook 把入口页改成 rwxp 且从不还原：按 16 字节（最多跨 2 页）记权限，成败都改回去。
        Syscall::CodePageProtection pages[2] = {};
        const size_t page_count = Syscall::capture_code_pages(
                reinterpret_cast<uintptr_t>(request.target), 16, pages, 2);

        if (shadowhook_prepare()) {
            outcome = shadowhook_install(request);
        }
        if (page_count != 0) {
            Syscall::restore_code_pages_strict(pages, page_count);
        }
    } else if constexpr (Hook::kInlineFramework == Hook::InlineFramework::kDobby) {
        outcome = dobby_install(request);
    }

    if (outcome == Hook::InlineOutcome::kInstalled) {
        record_entry(request.target, kMarkOurs);
    } else if (outcome == Hook::InlineOutcome::kHookedByOther) {
        record_entry(request.target, kMarkForeign);
    }
    return outcome;
}

Hook::InlineOutcome patch_inline_once(const Hook::Install &request) noexcept {
    switch (lookup_entry(request.target)) {
        case kMarkOurs:
            return Hook::InlineOutcome::kAlreadyHooked;
        case kMarkForeign:
            return Hook::InlineOutcome::kHookedByOther;
        default:
            break;
    }

    Syscall::PatchGuard guard;

    // 拿到锁后必须重查：并发线程可能刚在锁内补过同一入口，再补会写坏 trampoline。
    switch (lookup_entry(request.target)) {
        case kMarkOurs:
            return Hook::InlineOutcome::kAlreadyHooked;
        case kMarkForeign:
            return Hook::InlineOutcome::kHookedByOther;
        default:
            break;
    }
    return patch_inline_entry(request);
}

// kHookedByOther 不算成功：替换实现根本不会被执行，调用方必须保留保底路径。
bool install_inline_leg(const Hook::Install &request) noexcept {
    const Hook::InlineOutcome outcome = patch_inline_once(request);
    return outcome == Hook::InlineOutcome::kInstalled ||
           outcome == Hook::InlineOutcome::kAlreadyHooked;
}

bool install_plt_leg(const Hook::Install &request) noexcept {
    Hook::Install plt_request = request;
    if (target_may_be_rewritten(request.target)) {
        plt_request.publish = nullptr;
    }

    bool registered = false;
    if constexpr (Hook::kPltFramework == Hook::PltFramework::kBytehook) {
        bytehook_install(plt_request, &registered);
    } else if constexpr (Hook::kPltFramework == Hook::PltFramework::kLsplt) {
        lsplt_install(plt_request, &registered);
    }
    return registered;
}

}  // namespace

void Hook::log_config() noexcept {
    LOGI("hook backend: inline=%s plt=%s", inline_backend_name(), plt_backend_name());
    if constexpr (!uses_inline_hook()) {
        LOGE("hook backend: kInlineFramework is kNone; no hook can be installed");
    }
}

bool Hook::prepare() noexcept {
    if constexpr (kInlineFramework == InlineFramework::kShadowhook) {
        if (!shadowhook_prepare()) {
            LOGE("hook backend: shadowhook (inline) is unavailable");
        }
    }
    if constexpr (kPltFramework == PltFramework::kBytehook) {
        return bytehook_prepare();
    } else if constexpr (kPltFramework == PltFramework::kLsplt) {
        return lsplt_prepare();
    }
    return true;
}

bool Hook::install(const Install &request) noexcept {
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

    // PLT 优先且不与 inline 叠加：登记成功即报成功，再补 inline 会重复拦截。
    if constexpr (uses_plt_hook()) {
        if (install_plt_leg(request)) {
            return true;
        }
    }
    return install_inline_leg(request);
}

void *Hook::slot_get(const Slot &slot) noexcept {
    return slot.fn.load(std::memory_order_acquire);
}

// 两个别名槽（arm64 上 open / open64 可能不同址）取第一个已发布的。
void *Hook::slot_get2(const Slot &first, const Slot &second) noexcept {
    void *value = first.fn.load(std::memory_order_acquire);
    return value != nullptr ? value : second.fn.load(std::memory_order_acquire);
}

void Hook::slot_publish(Slot &slot, void *fn) noexcept {
    if (fn == nullptr) {
        return;
    }
    void *expected = nullptr;
    slot.fn.compare_exchange_strong(expected, fn, std::memory_order_acq_rel);
}

bool Hook::slot_available(const Slot &slot) noexcept {
    return slot.fn.load(std::memory_order_acquire) != nullptr;
}

void Hook::publish_to_slot(dobby_dummy_func_t original, void *context) noexcept {
    Slot *slot = static_cast<Slot *>(context);
    if (slot != nullptr) {
        slot_publish(*slot, reinterpret_cast<void *>(original));
    }
}

}  // namespace box
