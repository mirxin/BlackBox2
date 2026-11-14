#ifndef BOX_IO_HOOK_CALL_H
#define BOX_IO_HOOK_CALL_H

#include "hook/hook_slot.h"

namespace box::io {

// 取第一个已发布的槽：arm64 上 *64 别名可能不同址，安装器去重后只发布其中一个。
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
