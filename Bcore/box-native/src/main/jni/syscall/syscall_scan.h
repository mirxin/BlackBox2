#ifndef BOX_SYSCALL_SCAN_H
#define BOX_SYSCALL_SCAN_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

// 机制层：/proc/self/maps 解析、当前可执行区间、svc #0 扫描、Dobby 补丁串行化。
//
// 本层不含任何 syscall 语义（语义在 hooks/），也不含安装策略（策略在 syscall_hook），
// 因此可以被其它模块（crc 等）单独复用。
namespace box::syscall_hook
{

    // ---------------------------------------------------------------------------
    // Dobby 补丁锁
    // ---------------------------------------------------------------------------
    //
    // DobbyInstrument 共用全局执行内存池与页表改写，不保证线程安全。加载线程、
    // 后台扫描线程、exec-mem 监听都可能并发调用，必须串行化；否则现象是“补丁写到
    // 别人映射上 / 往只读页写入”这类对不上号的崩溃。
    // 只包住 DobbyInstrument 本身：持锁期间不要跑业务回调，否则回调再次 instrument 会自锁。
    std::mutex &patch_mutex();

    class PatchGuard
    {
    public:
        PatchGuard() : lock_(patch_mutex()) {}

        PatchGuard(const PatchGuard &) = delete;
        PatchGuard &operator=(const PatchGuard &) = delete;

    private:
        std::lock_guard<std::mutex> lock_;
    };

    // ---------------------------------------------------------------------------
    // maps
    // ---------------------------------------------------------------------------

    struct MapsEntry
    {
        uintptr_t start = 0;
        uintptr_t end = 0;
        uint64_t offset = 0;
        char perm[8] = {};
        char path[PATH_MAX] = {};
    };

    // 逐行遍历 /proc/self/maps，fn 返回 false 提前结束。
    //
    // 内部用 raw syscall 读，不经 stdio，也不经 libc 的 open/read/close：本函数会在
    // Dobby 回调里被调用，走被 hook 的 read 会递归甚至死锁；hide 模块的 read/close
    // hook 也依赖 fd 记账，绕开它们才安全。返回 false 仅表示 maps 打不开。
    bool for_each_maps_entry(const std::function<bool(const MapsEntry &)> &fn);

    const char *basename_of(const char *path);

    // 去掉 maps 路径末尾的 " (deleted)"。
    std::string strip_deleted_suffix(const char *path);

    // foo.so / foo.so.1：排除 .apk / .oat / .vdex 等同样会被 mmap 的文件。
    bool path_has_shared_object_suffix(const char *path);

    bool is_system_library_path(const char *path);

    // 应用 so：绝对路径、共享库后缀、不在系统库目录、不是本框架自己加载的库。
    bool is_app_so_path(const char *path);

    // dlopen 请求路径的快速过滤，避免每次加载都解析 maps。
    bool is_worth_scanning(const char *requested_path);

    struct MemoryRangeState
    {
        bool fully_mapped = false;
        bool all_executable = false;
        bool all_readable = false;
    };

    // 查询 [address, address + length) 的映射状态。
    // 返回 false 表示查询失败；区间有空洞时返回 true 但 fully_mapped == false。
    bool query_memory_range(uintptr_t address, size_t length, MemoryRangeState *state);

    // ---------------------------------------------------------------------------
    // 安全读取与打补丁前置校验
    // ---------------------------------------------------------------------------
    //
    // 扫描和安装都可能与 dlclose / mprotect(PROT_NONE) 并发，所以本模块从不直接
    // 解引用目标内存：读一律走 process_vm_readv，最坏情况只是读到 0 字节。
    // 不用 libc 的 process_vm_readv：crc 模块 hook 了它并在 pid == self 时应答。

    // 返回实际拷入 out 的字节数：页不可读时小于 size，完全失败为 0。
    size_t read_self_memory(uintptr_t address, void *out, size_t size);

    size_t page_size_bytes();

    bool is_syscall_instruction(uintptr_t address);

    // Dobby 往这一页写补丁之前先确认：页完整落在一个可读可执行的映射里，且加写
    // 权限能成功 —— MAP_SHARED 只读文件映射上 mprotect(PROT_WRITE) 会 EACCES，而
    // Dobby 的 memcpy 不检查返回值，直接写会 SIGSEGV。内部会恢复原权限。
    bool prepare_code_page_for_patch(uintptr_t address);

    // 一页在补丁之前的访问权限。
    struct CodePageProtection
    {
        uintptr_t page = 0;   // 页基地址
        int protection = 0;   // PROT_READ / PROT_WRITE / PROT_EXEC 的组合
    };

    // 记录 [address, address + length) 覆盖到的每一页的当前权限。
    //
    // DobbyInstrument 的补丁可能跨页（站点落在页尾附近时，16 字节会压到下一页），
    // 而 Dobby 的 DobbyCodePatch 会把改写到的每一页都强制设成 r-x 且不还原，
    // 所以在 patch 之前要把这些页的权限都记下来 —— 事后看 maps 已经晚了。
    //
    // 返回实际记录到的页数（最多 capacity 页）。某页跨映射、找不到或权限全无时
    // 跳过它，返回的数量可能小于实际覆盖的页数；调用方按返回值恢复即可。
    size_t capture_code_pages(uintptr_t address, size_t length,
                              CodePageProtection *out, size_t capacity);

    // 把 capture_code_pages 记录的页权限恢复回去。
    //
    // 原本就不含 PROT_WRITE 的页（普通代码段）不动：Dobby 留下的 r-x 正是原样。
    // 原本可写的页（JIT、自解压 stub、Mod 的 direct-patch 代码）必须补回写权限，
    // 否则它之后的自改写会直接 SIGSEGV。
    void restore_code_pages(const CodePageProtection *pages, size_t count);

    // 严格恢复：对 capture 记录的每一页都无条件 mprotect 回原权限。
    //
    // 与 restore_code_pages 的区别：后者只补回「原本含 PROT_WRITE 的页」，因为它
    // 假设补丁框架会把普通代码段留在 r-x（Dobby 的 DobbyCodePatch 确实如此）。
    // 但 ShadowHook 的 arm64 inline 补丁把被 hook 函数入口页 mprotect 成 rwxp 且
    // 从不还原 —— 普通代码段（原本 r-x、不含 W）也被留在 rwxp，/proc/self/maps 里
    // 的 libc 代码页因此变成「可写可执行」，被检测方报权限异常。这种情况下必须
    // 对不含 W 的页也 mprotect 回原权限，故不能用 restore_code_pages，用本函数。
    void restore_code_pages_strict(const CodePageProtection *pages, size_t count);

    // ---------------------------------------------------------------------------
    // 当前可执行区间（ELF PT_LOAD|PF_X ∩ maps 的 r+x 映射）
    // ---------------------------------------------------------------------------
    //
    // 调用方拿到的区间一定来自 maps，可直接读；maps 打不开时宁可不扫，也不退回
    // 纯 ELF 段（那会去读被 mprotect 掉的不可读页）。
    struct ExecRange
    {
        uintptr_t start = 0;
        uintptr_t end = 0;
    };

    bool collect_exec_maps_ranges(const std::string &file_path, std::vector<ExecRange> *out);

    // phdr 用 const void* 传入，避免头文件把 <link.h> / ElfW 暴露给调用方。
    void collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                 const void *phdr, size_t phnum,
                                 std::vector<ExecRange> *out);

    // 在 dl_iterate_phdr 里定位已加载的 SO 并返回其可执行区间。
    // 匹配顺序：完整路径 → basename（仅当唯一）→ 纯 maps r+x 兜底。
    bool collect_loaded_library_ranges(const std::string &path, std::vector<ExecRange> *out);

    // 只问“库是否已被 linker 收编”。dl_iterate_phdr 需要 linker 锁，加载线程还卡在
    // dlopen 里时这里会阻塞，返回即说明加载已完成，因此可当作安全的就绪判据。
    bool is_library_linked(const std::string &path);

    // main executable 的可执行区间。返回 false 表示它是系统程序（app_process /
    // linker64），不是“直接启动的应用 ELF”，不应扫描。
    bool collect_main_executable_ranges(std::string *path, std::vector<ExecRange> *out);

    // ---------------------------------------------------------------------------
    // svc #0 扫描
    // ---------------------------------------------------------------------------

    // source 仅用于日志；syscall_number 为 -1 表示静态不可知；返回 false 中止扫描。
    using SyscallSiteVisitor = bool (*)(const char *source, int syscall_number, void *site);

    // mprotect 增加执行权限时是否扫描目标内存（只发现不 hook）。
    // preload 阶段由 BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK 初始化，运行期可再打开。
    extern std::atomic<bool> all_executive_mem_syscall_hook;

    void set_all_executive_mem_syscall_hook(bool enabled);
    bool is_all_executive_mem_syscall_hook_enabled();
    void load_all_executive_mem_syscall_hook_from_env();

    // exec-mem 监听（mprotect hook）的按需安装回调。mprotect 是进程里最频繁的 syscall
    // 之一，默认不装；监听打开时由策略层登记的实现补装。
    using ExecMemHookInstaller = int (*)();
    void set_exec_mem_hook_installer(ExecMemHookInstaller installer);

    // 扫描一段区间里的 svc #0。
    //
    // 输入区间必须整段可读；require_executable 为真时还必须整段可执行，否则一个站点
    // 都不扫（fail-closed）。读内存走 read_self_memory 分块拷贝，所以扫描途中页面被
    // dlclose / mprotect 掉只会少发现站点，不会崩。
    // aborted 非空时写入“visitor 是否请求中止”。
    int scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                          SyscallSiteVisitor visitor, bool *aborted = nullptr,
                          bool require_executable = true);

    // 逐段扫描一组区间，visitor 请求中止时提前返回。返回发现的 svc 数量。
    int scan_exec_ranges(const char *source, const std::vector<ExecRange> &ranges,
                         SyscallSiteVisitor visitor);

    // 处理一次加载：按请求路径排除系统库 / 注入库，再从 maps 解析真实映射路径，
    // 对其中属于应用 so 的库扫描“当前可执行的区间”。返回本次真正扫描的库数量。
    // 只有成功解析出可执行区间才记为已扫描，否则下次同名加载会重试。
    int scan_loaded_library(const char *requested_path, SyscallSiteVisitor visitor);

    int scan_main_executable(SyscallSiteVisitor visitor);

    // maps 里存在 libart.so / libandroid_runtime.so 即为 Android Java 进程。
    bool is_android_java_process();

    // Virtual Android Application 分支：扫描已加载且 linker 可见的应用 so。
    int record_virtual_application_libraries(SyscallSiteVisitor visitor);

} // namespace box::syscall_hook

extern "C"
{
    // 供 JNI / 宿主跨库设置该标志（C 链接，便于 dlsym）。
    void box_vm_set_all_executive_mem_syscall_hook(bool enabled);
    int box_vm_is_all_executive_mem_syscall_hook_enabled(void);
}

#endif // BOX_SYSCALL_SCAN_H
