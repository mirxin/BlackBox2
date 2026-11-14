#ifndef BOX_HOOK_DOBBY_DOBBY_BACKEND_H
#define BOX_HOOK_DOBBY_DOBBY_BACKEND_H

#include <cstddef>
#include <cstdint>

#include "hook/hook_backend.h"

// Dobby inline 后端：改写函数入口，进程级生效。
namespace box::hook {

// Dobby arm64 写入的字节数：距离 < 4GB 用 [adrp,add,br] 共 12 字节，否则 16。
// 必须与 Dobby GenerateNormalTrampolineBuffer 一致。
inline size_t trampoline_patch_size(const void *from, const void *to) {
    const uintptr_t from_addr = reinterpret_cast<uintptr_t>(from);
    const uintptr_t to_addr = reinterpret_cast<uintptr_t>(to);
    const uintptr_t distance =
            from_addr > to_addr ? from_addr - to_addr : to_addr - from_addr;
    const uintptr_t kAdrpRange = static_cast<uintptr_t>(1) << 32;
    return distance < kAdrpRange ? 12 : 16;
}

// 函数比补丁短时 Dobby 会写坏紧邻的下一个符号（Android 16 上 symlink 只有 12 字节，
// 其后是 sysconf，16 字节补丁压过去后下一次 hook 内部调用 sysconf 直接 SIGILL）。
bool has_room_for_patch(const void *target, size_t patch_size);

InlineOutcome dobby_install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_DOBBY_DOBBY_BACKEND_H
