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

// 入口补丁记录：一张定长开地址哈希表。函数入口至少 4 字节对齐，低 2 位空闲，
// 用来放标记：
//   kOurs    本项目的补丁已落到这个入口；
//   kForeign 入口已不是原始字节，但补丁不是我们下的（别的框架先占了）。
// 两种标记都意味着「这个地址不能再被当成原始实现发布」。
enum class EntryMark : uintptr_t {
    kNone = 0,
    kOurs = 1,
    kForeign = 2,
};

constexpr size_t kEntryCapacity = 1024;  // 必须是 2 的幂
constexpr size_t kEntryProbeLimit = 64;
constexpr uintptr_t kEntryAddressMask = ~static_cast<uintptr_t>(3);

std::atomic<uintptr_t> g_entries[kEntryCapacity];
// 单调：一旦有地址没能记住就 false，之后不再变回 true。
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
        const size_t index = (base + probe) & (kEntryCapacity - 1);
        const uintptr_t value = g_entries[index].load(std::memory_order_acquire);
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
        const size_t index = (base + probe) & (kEntryCapacity - 1);
        uintptr_t expected = g_entries[index].load(std::memory_order_acquire);
        for (;;) {
            const EntryMark existing = entry_mark_of(expected, target);
            if (existing == EntryMark::kOurs) {
                return;  // 我们的补丁优先，不被 kForeign 覆盖。
            }
            if (existing == mark) {
                return;
            }
            if (expected != 0 && existing == EntryMark::kNone) {
                break;  // 这个槽被别的地址占了，探测下一个。
            }
            if (g_entries[index].compare_exchange_weak(
                    expected, address | static_cast<uintptr_t>(mark),
                    std::memory_order_acq_rel)) {
                return;
            }
        }
    }
    // 探测链用尽：这个地址「补过没有」从此不可知，按最坏情况处理。
    g_entry_record_complete.store(false, std::memory_order_release);
}

// 入口是否可能已不是原始字节：记录不完整时「不在表里」不能证明没改过。
bool target_may_be_rewritten(const void *target) noexcept {
    return lookup_entry(target) != EntryMark::kNone ||
           !g_entry_record_complete.load(std::memory_order_acquire);
}

// 真正下一次 inline 补丁。调用方必须已持有 PatchGuard：capture → 补丁 → restore
// 是不可分割的页权限操作，这里再拿锁会死锁。
InlineOutcome patch_inline_entry(const HookInstall &request) noexcept {
    InlineOutcome outcome = InlineOutcome::kFailed;

    if constexpr (config::kInlineFramework ==
                  config::InlineFramework::kShadowhook) {
        // ShadowHook 把入口页 mprotect 成 rwx 且不还原，必须自己记录并严格还原。
        // 按 16 字节覆盖（Dobby 的上限）算，最多跨 2 页。
        box::syscall_hook::CodePageProtection pages[2] = {};
        const size_t page_count = box::syscall_hook::capture_code_pages(
            reinterpret_cast<uintptr_t>(request.target), 16, pages, 2);

        if (shadowhook_prepare()) {
            outcome = shadowhook_install(request);
        }
        if (page_count != 0) {
            // 查重/失败路径也可能已降权，成败都要还原。
            box::syscall_hook::restore_code_pages_strict(pages, page_count);
        }
    } else if constexpr (config::kInlineFramework ==
                         config::InlineFramework::kDobby) {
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
            // 入口上已是别人的补丁，再写一遍只会把那条 trampoline 写坏。
            return InlineOutcome::kHookedByOther;
        case EntryMark::kNone:
            break;
    }
    // 锁只包 inline 腿：它是唯一改写代码页权限的腿。
    box::syscall_hook::PatchGuard guard;
    return patch_inline_entry(request);
}

// inline 腿：返回入口是否已由本项目的补丁拦住。只认我们自己的补丁 ——
// kHookedByOther 说明替换实现根本不会被执行，不能报成功，否则调用方会跳过自己的
// 保底路径。
bool install_inline_leg(const HookInstall &request) noexcept {
    const InlineOutcome outcome = patch_inline_once(request);
    return outcome == InlineOutcome::kInstalled ||
           outcome == InlineOutcome::kAlreadyHooked;
}

// PLT 腿：返回长期任务是否登记成功。登记成功即「已加载的 ELF 改过 GOT、之后加载的
// ELF 由后端自己补」，所以对调用方来说和「装上了」等价。
//
// 只在 uses_plt_hook() 为真时被调用，因此 kNone 不在这里处理。
bool install_plt_leg(const HookInstall &request) noexcept {
    HookInstall plt_request = request;
    if (target_may_be_rewritten(request.target)) {
        // 入口已跳到替换实现：再把 dlsym 地址当原始实现发布，转发就会跳回自己。
        plt_request.publish = nullptr;
    }

    bool registered = false;
    if constexpr (config::kPltFramework == config::PltFramework::kBytehook) {
        bytehook_install(plt_request, &registered);
    } else if constexpr (config::kPltFramework == config::PltFramework::kLsplt) {
        // LSPlt 只报「这次提交是否全部成功」，不报改了几处 GOT；这里只关心这条符号
        // 有没有被收进长期登记表。
        (void) lsplt_install(plt_request, &registered);
    }
    return registered;
}

}  // namespace

void log_backend_config() noexcept {
    LOGI("hook backend: inline=%s plt=%s", inline_backend_name(),
         plt_backend_name());
    if constexpr (!uses_inline_hook()) {
        // kInlineFramework 是必配项，kNone 只可能是 hook_config.h 被改错。
        LOGE("hook backend: kInlineFramework is kNone; no hook can be installed");
    }
}

bool prepare() noexcept {
    if constexpr (config::kInlineFramework ==
                  config::InlineFramework::kShadowhook) {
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
    // inline 腿是必配项。kNone 时没有任何腿可用，log_backend_config 已报过错。
    if constexpr (!uses_inline_hook()) {
        return false;
    }

    // force_inline：只走 inline。这类点要求进程级生效，而 PLT 只登记长期任务就报成功，
    // 会把调用方后面的保底路径挡掉。
    if (request.force_inline) {
        return install_inline_leg(request);
    }

    // PLT 优先：配了就先只装 PLT，不与 inline 叠加。
    if constexpr (uses_plt_hook()) {
        if (install_plt_leg(request)) {
            return true;
        }
        // 登记失败（init 失败 / 模式冲突 / 任务被丢弃）才往下落。
    }

    // PLT 未配置或没起来：整表退回 inline。
    return install_inline_leg(request);
}

}  // namespace box::hook
