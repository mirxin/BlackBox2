#ifndef BOX_HOOK_LSPLT_LSPLT_BACKEND_H
#define BOX_HOOK_LSPLT_LSPLT_BACKEND_H

#include <cstddef>

#include "hook/hook_backend.h"

// LSPosed/LSPlt 的 PLT/GOT 后端：与 ByteHook 同一条腿，但定位方式不同 —— 它按
// (dev, inode) 认定「哪个 ELF 的 GOT」要被改，在**那个 ELF 自己的** .rel.plt /
// .rel.dyn 里找符号的槽并直接写。没有 dl-init 监视，所以之后才加载的 so 由我们补：
// 后端在 syscall 模块登记一个加载观察者（syscall/syscall_hook.h），每次 dlopen 返回
// 时重扫 maps，把新出现的 ELF 补登记上再提交。
//
// 与 ByteHook 的差异（LSPlt 的固有行为，不是实现缺陷）：
//   * 只按符号名定位 GOT 槽，无法校验槽里原本是否指向 callee 导出的那个函数，
//     因此 HookInstall::callee 在本后端被忽略；
//   * 一次 RegisterHook 只入表，必须 CommitHook() 才落地，backup 也才有值；本项目的
//     原始实现一律来自调用方 dlsym 的结果，故不走 backup；
//   * 它把被 hook 的 ELF 内存段换成匿名副本（原文件映射 mremap 到别处），被 hook 的
//     库在 /proc/self/maps 里因此多一段匿名映射 —— 框架自己的库不会（下面按 self
//     名单排除；LSPlt 对自身 inode 也不做备份）。
namespace box::hook {

// 进程级初始化：登记加载观察者。幂等；失败后不再重试。
bool lsplt_prepare() noexcept;

// 是否已经初始化成功。
bool lsplt_ready() noexcept;

// 安装 PLT 侧的 hook。*registered 为 true 表示该符号已进入长期登记表，语义与
// ByteHook 的「任务登记成功」一致：此刻不一定有 ELF 用过这个符号，之后加载的 so 由
// 加载观察者补上。返回值只反映登记本身是否成功（初始化失败 / 表满为 false），
// 与「这次改了几处 GOT」无关 —— LSPlt 不报告这个数，所以没有计数值可用。
bool lsplt_install(const HookInstall &request, bool *registered) noexcept;

}  // namespace box::hook

#endif  // BOX_HOOK_LSPLT_LSPLT_BACKEND_H
