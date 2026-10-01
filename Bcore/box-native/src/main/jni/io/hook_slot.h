#ifndef BOX_IO_HOOK_SLOT_H
#define BOX_IO_HOOK_SLOT_H

#include <dlfcn.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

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

// Dobby arm64 普通 trampoline 会直接在函数入口写入这么多字节：
//   |from - to| < 4GB -> [adrp, add, br]        = 12 字节
//   否则              -> [ldr, br, literal]     = 16 字节
// 此处必须与 Dobby GenerateNormalTrampolineBuffer 的判断保持一致。
inline size_t trampoline_patch_size(const void *from, const void *to) {
    const uintptr_t from_addr = reinterpret_cast<uintptr_t>(from);
    const uintptr_t to_addr = reinterpret_cast<uintptr_t>(to);
    const uintptr_t distance =
        from_addr > to_addr ? from_addr - to_addr : to_addr - from_addr;
    const uintptr_t kAdrpRange = static_cast<uintptr_t>(1) << 32;
    return distance < kAdrpRange ? 12 : 16;
}

// 判断函数入口是否装得下 Dobby 的补丁。
//
// Dobby 的无条件补丁会原样覆盖函数开头 patch_size 个字节；如果函数本身比补丁
// 还短，就会连带写坏紧邻的下一个函数。真实案例（Android 16 bionic）：
//     symlink  大小 12 字节，紧随其后就是 sysconf(860 字节)
// 16 字节补丁会覆盖 sysconf 入口，导致下一次 DobbyHook 内部调用 sysconf 时 SIGILL。
//
// 用 dladdr 检查补丁最后一个字节是否仍落在同一个符号内：不是就说明会越界。
inline bool has_room_for_patch(const void *target, size_t patch_size) {
    Dl_info self{};
    if (dladdr(target, &self) == 0 || self.dli_saddr == nullptr) {
        return false;
    }
    if (self.dli_saddr != target) {
        return false;  // 不是符号起点，保守放弃
    }

    Dl_info last{};
    const char *last_byte = static_cast<const char *>(target) + patch_size - 1;
    if (dladdr(last_byte, &last) == 0 || last.dli_saddr == nullptr) {
        return false;
    }
    return last.dli_saddr == self.dli_saddr;
}

// 安装一个 inline Hook，并在成功时把 trampoline 发布到 slot。
//
// 返回 false 的几种情形：
//   1. 符号不存在 / DobbyHook 失败 —— hook 未生效，调用点走 syscall；
//   2. 函数太短、补丁会覆盖邻居 —— 主动跳过，避免写坏其它 libc 函数；
//   3. hook 生效但没有拿到 trampoline —— 回滚补丁。
template <typename Fn, typename HookedFn>
bool install_hook_slot(void *target, HookedFn hooked, HookSlot<Fn> &slot,
                       const char *name) {
    if (target == nullptr) {
        LOGE("hook %s: symbol not found", name);
        return false;
    }

    const size_t patch_size = trampoline_patch_size(
        target, reinterpret_cast<const void *>(reinterpret_cast<dobby_dummy_func_t>(hooked)));
    if (!has_room_for_patch(target, patch_size)) {
        LOGW("skip %s: function too small for a %zu-byte patch (would clobber neighbour)",
             name, patch_size);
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
    // LOGI("hook %s ok", name);
    return true;
}

}  // namespace box::io

#endif  // BOX_IO_HOOK_SLOT_H
