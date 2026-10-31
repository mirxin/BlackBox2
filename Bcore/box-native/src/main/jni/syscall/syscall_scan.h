#ifndef BOX_SYSCALL_SCAN_H
#define BOX_SYSCALL_SCAN_H

#include <stddef.h>
#include <stdint.h>

#include <atomic>

// syscall 扫描的公共操作层：只负责“找 svc #0”及判定（应用 so、mprotect 是否
// 增加执行权限、main executable 定位），不负责安装 Dobby instrumentation：
// 具体是 hook 还是只记录，由调用方传入的 visitor 决定。
//
// 依赖方向（单向）：
//   maps_util  ←  exec_ranges  ←  syscall_scan  ←  loader_watch / syscall_hook
// maps_util 不依赖任何其它 syscall 文件，loader_watch 与 syscall_hook 互不依赖。
namespace box::syscall_hook
{

    // 扫描到一条 svc #0 时的回调。
    //
    // source         来源（so 路径 / "main-executable" / "mprotect" ...），仅用于日志
    // syscall_number 静态识别出的 syscall 号；-1 表示静态无法确定（运行时看 x8）
    // site           svc #0 指令地址
    //
    // 返回 false 可以中止本次扫描（scan_memory_range / scan_loaded_library 会尽快停下）。
    using SyscallSiteVisitor = bool (*)(const char *source, int syscall_number, void *site);

    // 全局标志：mprotect 增加执行权限时，是否扫描目标内存中的 syscall（只发现不 hook）。
    // preload 阶段由环境变量 BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK 初始化，
    // 其它模块也可以通过 set 接口在运行期打开/关闭。
    extern std::atomic<bool> all_executive_mem_syscall_hook;

    void set_all_executive_mem_syscall_hook(bool enabled);
    bool is_all_executive_mem_syscall_hook_enabled();
    void load_all_executive_mem_syscall_hook_from_env();

    // exec-mem 监听（mprotect hook）的按需安装回调。
    //
    // mprotect 是进程里被调用得最频繁的几个 syscall 之一，hook 它会把所有
    // mprotect 调用改道到 Dobby trampoline，装在不需要它的进程里是纯粹的风险
    // （ART 会用它调整 LRT / GC / JIT 页的属性）。因此默认配置下不安装，
    // 只有监听真正打开时才装：
    //   - preload 阶段由 BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK 打开时，模块自己安装；
    //   - 运行期通过 set_all_executive_mem_syscall_hook(true) 打开时，由这里登记的
    //     回调安装（syscall_hook 在 preload 时登记，本文件不反向依赖它）。
    using ExecMemHookInstaller = int (*)();
    void set_exec_mem_hook_installer(ExecMemHookInstaller installer);

    // 处理一次加载（dlopen / android_dlopen_ext 返回成功之后）：
    // 先按请求路径快速排除系统库 / 注入库，再从 /proc/self/maps 解析 requested_path
    // 实际映射到的文件路径，对其中属于应用 so 的库逐个扫描“当前可执行的区间”，
    // 并把每条 svc #0 交给 visitor。
    //
    // 同一个文件成功扫描之后才会去重；如果库还没出现在 dl_iterate_phdr 里，
    // 不会标记为已扫描，下次加载同名库时会重试。
    // 返回本次真正扫描的库数量。
    int scan_loaded_library(const char *requested_path, SyscallSiteVisitor visitor);

    // 扫描一段内存区间里的 svc #0（mprotect 增加执行权限时使用）。
    //
    // 调用方应保证区间来自 maps；本函数仍会再做一次整段可读校验，校验不通过
    // （且能确认区间不可读）时直接跳过，避免读不可读页触发 SIGSEGV。
    //
    // aborted 非空时写入“visitor 是否请求中止”。
    // 返回发现的 svc 数量。
    int scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                          SyscallSiteVisitor visitor, bool *aborted = nullptr);

    // 扫描当前进程 main executable 的可执行 PT_LOAD。
    // 仅当进程是“直接启动的 ELF”时才有意义（见 is_android_java_process）。
    // 返回发现的 svc 数量。
    int scan_main_executable(SyscallSiteVisitor visitor);

    // 当前进程是否为 Android Java 进程（Virtual Android Application）：
    // 判据是 maps 里存在 libart.so / libandroid_runtime.so。
    bool is_android_java_process();

    // Virtual Android Application 分支：只记录当前已加载的应用 so，不扫描、不 hook。
    // （preload 阶段理论上还拿不到应用稍后才 dlopen 的 so，因此这里只保留记录。）
    void record_virtual_application_libraries();

} // namespace box::syscall

extern "C"
{

    // 供 JNI / 宿主跨库设置该标志（C 链接，便于 dlsym）。
    void box_vm_set_all_executive_mem_syscall_hook(bool enabled);
    int box_vm_is_all_executive_mem_syscall_hook_enabled(void);

} // extern "C"

#endif // BOX_SYSCALL_SCAN_H
