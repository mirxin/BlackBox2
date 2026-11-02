#ifndef BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
#define BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H

#include <cstddef>

#include "hook/hook_backend.h"

// bytedance/bhook（ByteHook）PLT/GOT 后端。
//
// 与 Dobby 后端的本质区别：不改任何代码字节，只改写「调用者 ELF」的 GOT 槽。
// 配合 ShadowHook 的 dl-init 监视（ByteHook 内部注册），每个新 dlopen 进来的
// 访客 so（vapp 的 .so）在 linker 调用它的 constructors 之前就被逐个符号打上
// 补丁 —— 这就是「每一个 vapp 的 so 加载时对其实施 PLT/GOT hook」。
//
// 模式固定为 BYTEHOOK_MODE_MANUAL：
//   AUTOMATIC 模式的转发走 ByteHook 自己的 per-thread 帧栈（BYTEHOOK_CALL_PREV /
//   BYTEHOOK_STACK_SCOPE），要求每个替换函数都在栈上压帧；而本项目的 hooked_*
//   统一通过 HookSlot 里保存的原始地址转发（见 io/hook_call.h 的 pick_original /
//   dispatch），两者不兼容。MANUAL 模式下 ByteHook 直接把 GOT 槽改成 new_func，
//   并在改之前用 hooked 回调（status_code == ORIG_ADDR）交出原地址。
//
// 已知限制（MANUAL + PLT 的固有限制，不是实现缺陷）：
//   * 只覆盖经由 GOT 跳转的调用点；libc 内部互相直接调用、调用方 dlsym 得到的
//     函数指针都拦不住。需要全局覆盖时把 hook/hook_config.h 的
//     kInlineFramework 设成 kDobby 或 kShadowhook（两条腿会同时生效）。
//   * 同一地址的别名（arm64 上 stat/stat64）在调用者 ELF 里是不同的 GOT 槽，
//     必须按符号名分别安装，不能像 inline 后端那样按地址去重。
namespace box::hook {

// 进程级初始化（ShadowHook + ByteHook + 忽略名单）。幂等；失败后不再重试，
// 避免每条 hook 都刷一遍错误日志。
bool bytehook_prepare() noexcept;

// 后端是否已经成功初始化。
bool bytehook_ready() noexcept;

// 安装 PLT 侧的 hook。*registered 为 true 表示长期任务已登记（覆盖将来加载的
// 访客 so）；返回值为本次安装当刻改写掉的 GOT 项数量（可能为 0）。
size_t bytehook_install(const HookInstall &request, bool *registered) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_BYTEHOOK_BYTEHOOK_BACKEND_H
