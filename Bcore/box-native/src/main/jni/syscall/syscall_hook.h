#ifndef BOX_SYSCALL_HOOK_H
#define BOX_SYSCALL_HOOK_H

// syscall hook 模块的入口。
//
// preload 阶段完成三件事：
//   1. 监听加载入口：用 DobbyInstrument 在 dlopen / android_dlopen_ext 的入口
//      装观察点（只重定位一条指令，不改写函数体），应用 so 加载完成后扫描其中的
//      svc #0 并安装 Dobby instrumentation。
//
//      注意：绝不能 inline hook dlopen。bionic 的 dlopen 用
//      __builtin_return_address(0) 算出 caller_addr，linker 再用它反查调用方
//      所在的 so 并选择 namespace；inline hook 会把 caller_addr 变成本库里的
//      地址，namespace 随之变成应用的 namespace，vendor namespace 里的库就
//      找不到了（典型日志：qdgralloc: Failed to load libadreno_utils.so）。
//      实现细节见 loader_watch.h。
//   2. 如果当前进程是“直接启动的 ELF”，扫描该 ELF 的 executable PT_LOAD 并 hook；
//   3. Virtual Android Application 分支当前只记录其已加载的应用 so，不扫描
//      （preload 阶段理论上还看不到之后才 dlopen 的 so）。
//
// 运行期：具体 syscall 的语义全部在 syscall/hooks/ 下，根目录只负责分派。
//   - hooks/mprotect.cpp：all_executive_mem_syscall_hook 打开时，mprotect 转 +X 前
//     先扫描目标内存里的 svc #0，但只记录、不 hook（避免对 JIT/动态代码产生副作用）；
//   - hooks/open.cpp：打印进程打开的文件（svc 级 openat / openat2 观察者）。
//
// mprotect hook 本身是“按需安装”的：默认配置（BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK
// 未设置、也没人调用 set_all_executive_mem_syscall_hook(true)）下进程里不存在
// 这个 hook。原因是 hook mprotect 会把进程里每一次 mprotect 都改道到 Dobby
// trampoline，而 ART 正是用 mprotect 调整 LRT / GC / JIT 页属性的；在没有消费者
// 的进程里装它只有风险没有收益（历史日志里安装期与运行期各崩过一次）。
//
// 安装策略：**默认全覆盖**。
//   - 应用 so 里扫描到的每一个 svc 站点都会装上 DobbyInstrument，不按 syscall 号
//     过滤；静态解不出号的站点（-1，运行期才知道 x8）同样装。应用把 syscall
//     内联封装、或者用自定义调用约定绕开 libc 时，只有这样才能覆盖到。
//   - “要不要为某个号做事”推迟到运行期：on_syscall_instruction 先查一张 512 位的
//     消费者位图，没登记就立刻返回，Dobby 的 relay 继续执行原指令；登记过的号才
//     会分派到 hooks/ 里的实现。登记来源：
//       * register_svc_observer(...)（其它模块的 raw svc 拦截需求）；
//       * __NR_mprotect 在安装时无条件登记（是否真扫描由 exec-mem 监听开关决定）。
//   - 需要做 A/B 排查时可设 BOX_VM_SYSCALL_SKIP_UNKNOWN_SITES=1，临时只跳过 -1 站点。
// 由于会真的改写应用 so 的代码页，补丁必须等库加载完成（linker 可见）之后再做，
// 见 loader_watch.cpp 里的就绪判据；Dobby 安装本身用 patch_lock.h 串行化。
//
// 本文件只保留“安装策略 + 编排”，加载入口/返回点在 loader_watch，扫描与判定在
// syscall_scan，运行期位图分派在 svc_dispatch，具体 syscall 语义在 syscall/hooks/。
//
// 其它模块如果需要在 raw svc 层做事（例如 crc 模块要改写 openat 的路径），
// 通过 register_svc_observer 注册观察者，不必自己再扫一遍 so。
#include <dobby.h>

#include "svc_dispatch.h"

namespace box::syscall_hook
{

    // preload 阶段入口。幂等。
    void preload_init();

    // 观察者类型、注册接口（register_svc_observer）与运行期消费者位图都在
    // svc_dispatch.h：安装是全量的，是否处理某个号由那里在运行期决定。
    // 这里把它包含进来，保持“include syscall_hook.h 即可注册观察者”的既有用法。

    // 安装加载入口观察点（dlopen / android_dlopen_ext），并在 exec-mem 监听已打开时
    // 安装 mprotect 监听。
    //
    // 幂等：加载入口安装成功之后再次调用只返回已安装数量。
    // 加载入口全部安装失败时不会标记为完成，允许下次重试。
    // 返回成功安装的 hook 数量。
    int install_raw_syscall_hook();

} // namespace box::syscall_hook

#endif // BOX_SYSCALL_HOOK_H
