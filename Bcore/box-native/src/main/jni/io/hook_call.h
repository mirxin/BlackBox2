#ifndef BOX_IO_HOOK_CALL_H
#define BOX_IO_HOOK_CALL_H

#include "hook/hook_slot.h"

// Hook 转发的统一入口：每个 hook 最终只有两个落点——已发布的 trampoline，或裸
// syscall。hook 本体只负责路径映射，选择实现与调用方式收在这里。
namespace box::io {

// 取第一个已发布的 trampoline。
//
// arm64 上 open/open64、mkstemp/mkstemp64、truncate/truncate64 这类别名可能落在
// 不同地址，安装器按地址去重后只会发布其中一个槽；只看主符号会漏掉已经装好的实现。
template <typename Fn>
inline Fn pick_original(const box::hook::HookSlot<Fn> &slot) {
    return slot.get();
}

template <typename Fn, typename... Rest>
inline Fn pick_original(const box::hook::HookSlot<Fn> &first, const Rest &...rest) {
    if (Fn original = first.get()) {
        return original;
    }
    return pick_original<Fn>(rest...);
}

// 有 trampoline 就走 trampoline，否则退回 syscall 实现（安装窗口 / hook 失败）。
template <typename Fn, typename Fallback, typename... Args>
inline auto dispatch(Fn original, Fallback fallback, Args... args)
        -> decltype(fallback(args...)) {
    if (original != nullptr) {
        return original(args...);
    }
    return fallback(args...);
}

}  // namespace box::io

#endif  // BOX_IO_HOOK_CALL_H
