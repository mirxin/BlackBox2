#ifndef BOX_SYSCALL_LOADER_WATCH_H
#define BOX_SYSCALL_LOADER_WATCH_H

#include "syscall_scan.h"

// 动态加载监听（dlopen / android_dlopen_ext）。
//
// 为什么不用 inline hook hook dlopen：
//   bionic 的实现是
//       void* dlopen(const char* filename, int flags) {
//           const void* caller_addr = __builtin_return_address(0);
//           return __loader_dlopen(filename, flags, caller_addr);
//       }
//   linker 再用 find_containing_library(caller_addr) 反查调用方所在的 so，取其
//   namespace 解析库名。inline hook 会改写 dlopen 入口，于是 caller_addr 变成
//   本库里的地址，namespace 随之变成应用的 namespace —— vendor namespace 里的
//   libadreno_utils.so 就找不到了（qdgralloc 的 “Failed to load libadreno_utils.so”）。
//
// DobbyInstrument 只在入口那条指令上装一个观察点，被 patch 的指令会被搬到
// trampoline 里执行，函数体本身没有被替换，寄存器与 LR 在进入函数体前都是原值。
// 因此 namespace 解析完全不受影响，也不需要 trampoline。
//
// DobbyInstrument 只有入口回调，没有返回回调。入口回调里能读到调用者
// `bl dlopen` 之后那条指令的地址，在它上面再装一个观察点：该指令执行时
// dlopen 已经返回、x0 就是 handle，于是扫描时机与 inline hook 完全一致。
namespace box::syscall_hook
{

    namespace loader_watch
    {

        // 安装加载入口观察点。返回成功安装的入口观察点数量。
        //
        // visitor 用于处理“加载完成后扫描到的 svc #0”（通常是 syscall_hook 的
        // hook_syscall_site）。返回 0 表示完全不可用（例如 dlopen 已被其它框架 patch），
        // 调用方可以下次重试；返回 >0 表示加载监听已经生效，不应重复安装。
        int install(SyscallSiteVisitor visitor);

        // 挂起 / 恢复加载事件处理。
        //
        // 安装 mprotect hook 时 Dobby 自己会改页属性、写代码，期间不应该响应加载事件。
        // 计数可嵌套：suspend()/resume() 必须成对调用。
        void suspend();
        void resume();
        bool suspended();

    } // namespace loader_watch

} // namespace box::syscall

#endif // BOX_SYSCALL_LOADER_WATCH_H
