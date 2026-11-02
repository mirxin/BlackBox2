#ifndef BOX_HOOK_DOBBY_DOBBY_BACKEND_H
#define BOX_HOOK_DOBBY_DOBBY_BACKEND_H

#include <cstddef>
#include <cstdint>

#include "hook/hook_backend.h"

// Dobby inline hook 后端。
//
// 直接改写目标函数入口的头几个字节，跳进替换实现；原始实现由 Dobby 生成的
// trampoline 提供。作用范围是进程级的：PLT 跳转、库内直接 bl、dlsym 得到的
// 函数指针，全部被拦截。
namespace box::hook {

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
bool has_room_for_patch(const void *target, size_t patch_size);

// 用 DobbyHook 安装一个 inline hook，成功时通过 request.publish 交回原始实现。
bool dobby_install(const HookInstall &request) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_DOBBY_DOBBY_BACKEND_H
