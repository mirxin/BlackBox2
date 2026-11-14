#ifndef BOX_HOOK_HOOK_SLOT_H
#define BOX_HOOK_HOOK_SLOT_H

#include <atomic>
#include <cstddef>

#include "dobby.h"
#include "hook/hook_backend.h"

namespace box::hook {

// 原始实现发布点：安装线程 publish，任意线程 get；未发布时 get() 为 nullptr。
// 只用一个原子指针 —— 拆成「标志 + 指针」会看到标志已置位却拿到空指针。
// PLT 后端按 ELF 重复发布同一实现，故 publish() 幂等（CAS 只认第一次）。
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

// target 必须是已解析的 dlsym 结果；symbol 必须是真实导出名（PLT 腿靠它定位 GOT 槽）。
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
    // 装上了但没拿到原始实现也算成功：替换实现会退回裸 syscall。
    return install(request);
}

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_SLOT_H
