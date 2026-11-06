#ifndef BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
#define BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H

#include <cstddef>

#include "hook/hook_backend.h"

// bytedance/bhook（ByteHook）PLT/GOT 后端：不改代码字节，只改写「调用者 ELF」的 GOT
// 槽。配合 ShadowHook 的 dl-init 监视，每个新 dlopen 的访客 so 在 constructors 之前
// 被逐符号打补丁。
//
// 模式固定为 BYTEHOOK_MODE_MANUAL：AUTOMATIC 要求替换函数用 BYTEHOOK_STACK_SCOPE()
// 压 per-thread 帧栈，而本项目的 hooked_* 统一经 HookSlot 的原始地址转发
// （io/hook_call.h），两者不兼容。
//
// 已知限制（PLT 固有，非实现缺陷）：
//   * 只覆盖经 GOT 跳转的调用点；libc 内部直接调用、dlsym 得到的函数指针都拦不住。
//   * 同一地址的别名（arm64 上 stat/stat64）在调用者 ELF 里是不同的 GOT 槽，必须按
//     符号名分别安装，不能像 inline 后端那样按地址去重。
namespace box::hook {

// 进程级初始化（ShadowHook + ByteHook + 忽略名单）。幂等；失败后不再重试。
bool bytehook_prepare() noexcept;

// 后端是否已经成功初始化。
bool bytehook_ready() noexcept;

// 安装 PLT 侧的 hook。*registered 为 true 表示长期任务已登记（覆盖将来加载的访客
// so）；返回值为本次安装改写掉的 GOT 项数量（可能为 0）。
size_t bytehook_install(const HookInstall &request, bool *registered) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
