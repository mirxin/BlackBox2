#ifndef BOX_HOOK_HOOK_SLOT_H
#define BOX_HOOK_HOOK_SLOT_H

#include <atomic>
#include <cstddef>

#include "dobby.h"
#include "hook/hook_backend.h"
#include "log.h"

// 通用 hook 基础设施。
//
// 这里只关心「一个函数被替换后，原始实现如何安全地暴露给业务线程」，
// 不关心被 hook 的是 libc / libart / 其它库，也不关心底层是 inline 补丁还是
// PLT/GOT 改写（那是 hook/hook_backend.h 的事）。与具体目标库相关的符号解析
// 放在 hook/libc/ 下（见 hook/libc/libc_hook.h），业务模块只依赖本文件即可。
namespace box::hook {

// 保存某个被 Hook 函数的原始实现。
//
// 线程模型：
//   - 安装线程在 hook 成功后调用 publish()；
//   - 任意线程（包括安装期间其它线程）调用 get()；
//   - get() 在 publish() 之前返回 nullptr，之后返回原始函数指针。
//
// 只有一个原子指针：既表示「有没有发布」，也表示「发布的是谁」。这样不存在
// 「标志已置位、指针还没写」的窗口 —— 分成两个变量时，读到 available() 为真的
// 线程可能拿到空指针，替换函数就会跳进地址 0。
//
// PLT 后端会在每个新 ELF 被加载时再次发布同一个原始实现（它在每个 ELF 上
// 单独改 GOT，回调按 ELF 触发），因此 publish() 必须是幂等的：只接受第一次。
template <typename Fn>
class HookSlot {
public:
    Fn get() const noexcept {
        return fn_.load(std::memory_order_acquire);
    }

    void publish(Fn fn) noexcept {
        if (fn == nullptr) {
            // 空指针表示「没有原始实现」，与「尚未发布」无法区分，直接丢弃。
            return;
        }
        // 只认第一次：PLT 后端按 ELF 逐个回调，后续的重发不应改变已生效的指针。
        Fn expected = nullptr;
        fn_.compare_exchange_strong(expected, fn, std::memory_order_acq_rel);
    }

    bool available() const noexcept {
        return fn_.load(std::memory_order_acquire) != nullptr;
    }

private:
    std::atomic<Fn> fn_{nullptr};
};

// 安装一个 hook，并在成功时把原始实现发布到 slot。
//
// target 必须已经解析好（dlsym 结果）；symbol 用于日志，PLT 后端另外用它定位
// 调用者 ELF 的 GOT 槽，所以必须是真实的导出名。callee 是目标库的 pathname 或
// basename，用来把 GOT 槽限定到「确实指向这个库」的那些。
//
// force_inline 用于「单个地址、必须进程级生效」的安装点（见 hook_backend.h
// 里 HookInstall::force_inline 的说明）。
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
        false,
    };
    const InstallResult result = install(request);
    if (!result.installed) {
        return false;
    }
    if (!slot.available()) {
        // 装上了但没拿到原始实现：替换实现只能退回裸 syscall，语义上仍然
        // 可用（io/hook_call.h 的 dispatch 就是这么写的），但要留痕。
        LOGW("hook %s: installed without original implementation; "
             "callers fall back to the raw syscall path",
             name);
    }
    return true;
}

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_SLOT_H
