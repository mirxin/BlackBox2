#ifndef BOX_HOOK_HOOK_SLOT_H
#define BOX_HOOK_HOOK_SLOT_H

#include <atomic>
#include <cstddef>

#include "dobby.h"
#include "hook/hook_backend.h"

namespace box::hook {

// 只用一个原子指针：拆成「标志 + 指针」会读到标志已置位却拿到空指针。PLT 后端按 ELF 重复发布，故 CAS 只认第一次。
template <typename Fn>
class HookSlot {
public:
    Fn get() const noexcept {
        return fn_.load(std::memory_order_acquire);
    }

    void publish(Fn fn) noexcept {
        if (fn == nullptr) {
            return;
        }
        Fn expected = nullptr;
        fn_.compare_exchange_strong(expected, fn, std::memory_order_acq_rel);
    }

    bool available() const noexcept {
        return fn_.load(std::memory_order_acquire) != nullptr;
    }

private:
    std::atomic<Fn> fn_{nullptr};
};

// target 必须是 dlsym 结果；symbol 必须是真实导出名（PLT 腿靠它定位 GOT 槽）。
template <typename Fn, typename HookedFn>
bool install_hook_slot(void *target, HookedFn hooked, HookSlot<Fn> &slot,
                       const char *name, const char *callee = "libc.so",
                       bool force_inline = false) {
    const HookInstall request{
        name,
        callee,
        target,
        reinterpret_cast<dobby_dummy_func_t>(hooked),
        [](dobby_dummy_func_t original, void *context) {
            static_cast<HookSlot<Fn> *>(context)->publish(
                reinterpret_cast<Fn>(original));
        },
        &slot,
        force_inline,
    };
    return install(request);
}

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_SLOT_H
