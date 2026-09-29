#ifndef BOX_IO_HOOK_SLOT_H
#define BOX_IO_HOOK_SLOT_H

#include <atomic>
#include <cstddef>

#include "dobby.h"
#include "log.h"

namespace box::io {

// 保存某个被 Hook 函数的原始实现（Dobby trampoline）。
//
// 线程模型：
//   - 安装线程在 DobbyHook 成功后调用 publish()；
//   - 任意线程（包括安装期间其它线程）调用 get()；
//   - get() 在 publish() 之前返回 nullptr，之后返回原始函数指针。
//
// 使用 acquire/release 语义，保证“指针写入”对读到 published=true 的线程可见，
// 避免原先直接读写全局裸指针造成的数据竞争与空指针调用。
template <typename Fn>
class HookSlot {
public:
    Fn get() const noexcept {
        if (!published_.load(std::memory_order_acquire)) {
            return nullptr;
        }
        return fn_.load(std::memory_order_relaxed);
    }

    void publish(Fn fn) noexcept {
        fn_.store(fn, std::memory_order_relaxed);
        published_.store(true, std::memory_order_release);
    }

    bool available() const noexcept {
        return published_.load(std::memory_order_acquire);
    }

private:
    std::atomic<Fn> fn_{nullptr};
    std::atomic<bool> published_{false};
};

// 安装一个 inline Hook，并在成功时把 trampoline 发布到 slot。
//
// 返回 false 的两种情形：
//   1. 符号不存在 / DobbyHook 失败 —— hook 未生效，调用点走 syscall；
//   2. hook 生效但没有拿到 trampoline —— 调用点走 syscall（功能降级但安全）。
template <typename Fn, typename HookedFn>
bool install_hook_slot(void *target, HookedFn hooked, HookSlot<Fn> &slot,
                       const char *name) {
    if (target == nullptr) {
        LOGE("hook %s: symbol not found", name);
        return false;
    }

    dobby_dummy_func_t trampoline = nullptr;
    const int ret =
        DobbyHook(target, reinterpret_cast<dobby_dummy_func_t>(hooked), &trampoline);
    if (ret != 0) {
        LOGE("hook %s failed: %d", name, ret);
        return false;
    }
    if (trampoline == nullptr) {
        // 没有 trampoline 就无法安全回退，撤销补丁，让函数恢复原状。
        LOGW("hook %s installed without trampoline; rolling back", name);
        DobbyDestroy(target);
        return false;
    }

    slot.publish(reinterpret_cast<Fn>(trampoline));
    LOGI("hook %s ok", name);
    return true;
}

}  // namespace box::io

#endif  // BOX_IO_HOOK_SLOT_H
