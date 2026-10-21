#ifndef BOX_SYSCALL_SCAN_H
#define BOX_SYSCALL_SCAN_H

#include <stddef.h>
#include <stdint.h>

#include <atomic>

// syscall 扫描的公共操作层。
//
// 本文件只负责“找 svc #0”及其判定逻辑（应用 so 定义、mprotect 是否增加执行权限、
// main executable 定位等），不负责安装 Dobby instrumentation：
// 具体是 hook 还是只记录，由调用方传入的 visitor 决定。
//
// 底层扫描复用 BinarySyscallFinder 的实现（findSyscalls / search_memory_syscall）。
namespace box::syscall {

// 扫描到一条 svc #0 时的回调。
//
// source         来源（so 路径 / "main-executable" / "mprotect" ...），仅用于日志
// syscall_number 静态识别出的 syscall 号；-1 表示静态无法确定（运行时看 x8）
// site           svc #0 指令地址
//
// 返回 false 可以中止本次扫描。
using SyscallSiteVisitor = bool (*)(const char *source, int syscall_number, void *site);

// 全局标志：mprotect 增加执行权限时，是否扫描目标内存中的 syscall（只发现不 hook）。
// preload 阶段由环境变量 BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK 初始化，
// 其它模块也可以通过 set 接口在运行期打开/关闭。
extern std::atomic<bool> all_executive_mem_syscall_hook;

void set_all_executive_mem_syscall_hook(bool enabled);
bool is_all_executive_mem_syscall_hook_enabled();
void load_all_executive_mem_syscall_hook_from_env();

// 系统库路径判定：/apex、/system、/vendor、/product、/odm ... 这些目录下的 so
// 由系统加载，不属于“应用 so”。
bool is_system_library_path(const char *path);

// 应用 so 判定：
//   - 必须是绝对路径且以 .so 结尾；
//   - 不能位于系统库目录（见上）；
//   - 不能是本框架注入的库（libvmpreload.so 等）。
bool is_app_so_path(const char *path);

// 处理一次 dlopen / android_dlopen_ext 的返回值：
// 从 /proc/self/maps 解析 requested_path 实际映射到的文件路径，对其中属于应用 so
// 的库逐个扫描 executable mapping，并把每条 svc #0 交给 visitor。
// 同一个文件只会扫描一次（跨多次 dlopen 去重）。
// 返回本次真正扫描的库数量。
int scan_loaded_library(const char *requested_path, SyscallSiteVisitor visitor);

// 扫描一段内存区间里的 svc #0（mprotect 增加执行权限时使用）。
// 返回发现的 svc 数量。
int scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                      SyscallSiteVisitor visitor);

// 扫描当前进程 main executable 的 executable PT_LOAD。
// 仅当进程是“直接启动的 ELF”时才有意义（见 is_android_java_process）。
// 返回发现的 svc 数量。
int scan_main_executable(SyscallSiteVisitor visitor);

// 当前进程是否为 Android Java 进程（Virtual Android Application）：
// 判据是 maps 里存在 libart.so / libandroid_runtime.so。
bool is_android_java_process();

// Virtual Android Application 分支：只记录当前已加载的应用 so，不扫描、不 hook。
// （preload 阶段理论上还拿不到应用稍后才 dlopen 的 so，因此这里只保留记录。）
void record_virtual_application_libraries();

// 一段内存当前的映射状态。
struct MemoryRangeState {
    bool fully_mapped = false;
    bool all_executable = false;
    bool all_readable = false;
};

// 查询 [address, address + length) 的映射状态。
// 返回 false 表示查询失败（maps 打不开 / 参数非法）。
bool query_memory_range(uintptr_t address, size_t length, MemoryRangeState *state);

}  // namespace box::syscall

extern "C" {

// 供 JNI / 宿主跨库设置该标志（C 链接，便于 dlsym）。
void box_vm_set_all_executive_mem_syscall_hook(bool enabled);
int box_vm_is_all_executive_mem_syscall_hook_enabled(void);

}  // extern "C"

#endif  // BOX_SYSCALL_SCAN_H
