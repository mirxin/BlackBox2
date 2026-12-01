#ifndef BOX_SYSCALL_H
#define BOX_SYSCALL_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include <mutex>
#include <string>
#include <vector>

#include <dobby.h>

namespace box
{
    // svc #0 站点扫描 / 插桩 / 库加载监听。
    //
    // 只插桩应用 SO：应用调用 libc 封装（openat/read...）时 svc 在 libc.so 里，
    // 不命中本模块的回调。插桩会改写应用 SO 的代码字节，因此只给已有消费者的
    // syscall 号装站点（见 syscall_hook.cpp 的 hook_syscall_site）。
    class Syscall
    {
    public:
        struct MapsEntry
        {
            uintptr_t start = 0;
            uintptr_t end = 0;
            uint64_t offset = 0;
            char perm[8] = {};
            char path[PATH_MAX] = {};
        };

        struct MemoryRangeState
        {
            bool fully_mapped = false;
            bool all_executable = false;
            bool all_readable = false;
        };

        struct CodePageProtection
        {
            uintptr_t page = 0;
            int protection = 0;
        };

        struct ExecRange
        {
            uintptr_t start = 0;
            uintptr_t end = 0;
        };

        using SvcObserver = void (*)(void *site, DobbyRegisterContext *context);
        using LibraryLoadObserver = void (*)(const char *path);
        using SyscallSiteVisitor = bool (*)(const char *source, int syscall_number, void *site);
        using MapsVisitor = bool (*)(const MapsEntry &entry, void *context);

        static constexpr int kMaxSvcObservers = 16;
        static constexpr int kSyscallMaskBits = 512;
        static constexpr int kMaxLibraryLoadObservers = 4;

        // mprotect 增加执行权限时扫描目标内存（只发现、不 hook）。编译期开关：
        // 关闭时整个 exec-mem 监听连同 226 的站点都不会装。
        static constexpr bool kAllExecutiveMemSyscallHook = true;

        // DobbyInstrument 共用全局执行内存池并改写页表，不保证线程安全，所有安装
        // 路径必须串行。持锁期间不跑业务回调：回调再次 instrument 会在不可重入的
        // mutex 上自锁。
        static std::mutex &patch_mutex();

        class PatchGuard
        {
        public:
            PatchGuard() : lock_(patch_mutex()) {}
            PatchGuard(const PatchGuard &) = delete;
            PatchGuard &operator=(const PatchGuard &) = delete;

        private:
            std::lock_guard<std::mutex> lock_;
        };

        // 逐行遍历 /proc/self/maps，visit 返回 false 提前结束。返回 false 仅表示
        // maps 打不开。
        //
        // 内部走 raw syscall，不经 libc 的 open/read：本函数会在 Dobby 回调里被
        // 调用，走被 hook 的 read 会递归，hide 模块的 fd 记账也不允许绕过。
        static bool for_each_maps_entry(MapsVisitor visit, void *context);

        static const char *basename_of(const char *path);

        // 去掉 maps 路径末尾的 " (deleted)"。
        static std::string strip_deleted_suffix(const char *path);

        // foo.so / foo.so.1：排除 .apk / .oat / .vdex 等同样会被 mmap 的文件。
        static bool path_has_shared_object_suffix(const char *path);

        static bool is_system_library_path(const char *path);

        // 应用 so：绝对路径、共享库后缀、不在系统库目录、不是本框架自己加载的库。
        static bool is_app_so_path(const char *path);

        // dlopen 请求路径的快速过滤，避免每次加载都解析 maps。
        static bool is_worth_scanning(const char *requested_path);

        // 区间有空洞时返回 true 但 fully_mapped == false。
        static bool query_memory_range(uintptr_t address, size_t length,
                                       MemoryRangeState *state);

        // 扫描和安装都可能与 dlclose / mprotect(PROT_NONE) 并发，所以从不直接解
        // 引用目标内存：读一律走 raw process_vm_readv（crc 模块 hook 了 libc 版本
        // 并在 pid == self 时返回替换后的数据）。
        // 返回实际拷入 out 的字节数：页不可读时小于 size，完全失败为 0。
        static size_t read_self_memory(uintptr_t address, void *out, size_t size);

        static size_t page_size_bytes();

        static bool is_syscall_instruction(uintptr_t address);

        // Dobby 往这一页写补丁前确认：页完整落在一个可读可执行的映射里，且加写
        // 权限能成功再恢复 —— MAP_SHARED 只读文件映射上 mprotect(PROT_WRITE) 会
        // EACCES，而 Dobby 的 memcpy 不检查返回值。
        static bool prepare_code_page_for_patch(uintptr_t address);

        // 记录 [address, address + length) 覆盖到的每一页的当前权限。
        //
        // DobbyCodePatch 会把改写到的每一页强制设成 r-x 且不还原，所以必须在补丁
        // 之前记下来。返回实际记录到的页数；跨映射的页会被跳过。
        static size_t capture_code_pages(uintptr_t address, size_t length,
                                         CodePageProtection *out, size_t capacity);

        // 只补回原本含 PROT_WRITE 的页（JIT / 自解压 stub / direct-patch 代码）。
        static void restore_code_pages(const CodePageProtection *pages, size_t count);

        // 无条件恢复每一页：ShadowHook 的 arm64 补丁把普通代码段也留在 rwxp，
        // 不还原会让 /proc/self/maps 里出现「可写可执行」的 libc 代码页。
        static void restore_code_pages_strict(const CodePageProtection *pages, size_t count);

        // 区间一定来自 maps 的 r+x 映射，可直接读；maps 打不开时宁可不扫，也不
        // 退回纯 ELF 段（那会去读已被 mprotect 掉的不可读页）。
        static bool collect_exec_maps_ranges(const std::string &file_path,
                                             std::vector<ExecRange> *out);

        // phdr 用 const void* 传入，避免头文件把 <link.h> / ElfW 暴露给调用方。
        static void collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                            const void *phdr, size_t phnum,
                                            std::vector<ExecRange> *out);

        // 匹配顺序：完整路径 → basename（仅当唯一）→ 纯 maps r+x 兜底。
        static bool collect_loaded_library_ranges(const std::string &path,
                                                  std::vector<ExecRange> *out);

        // dl_iterate_phdr 需要 linker 锁，加载线程还卡在 dlopen 里时这里会阻塞，
        // 返回即说明加载已完成，可当作就绪判据。
        static bool is_library_linked(const std::string &path);

        // main executable 的可执行区间。返回 false 表示它是系统程序
        // （app_process / linker64），不是「直接启动的应用 ELF」。
        static bool collect_main_executable_ranges(std::string *path,
                                                   std::vector<ExecRange> *out);

        // source 仅用于日志；syscall_number 为 -1 表示静态不可知；返回 false 中止扫描。
        // 输入区间必须整段可读（require_executable 时还必须可执行），否则一个站点
        // 都不扫（fail-closed）。
        static int scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                                     SyscallSiteVisitor visitor, bool *aborted = nullptr,
                                     bool require_executable = true);

        static int scan_exec_ranges(const char *source, const std::vector<ExecRange> &ranges,
                                    SyscallSiteVisitor visitor);

        // 从 maps 解析真实映射路径，对其中属于应用 so 的库扫描当前可执行区间。
        // 只有成功解析出区间才记为已扫描，否则下次同名加载会重试。
        static int scan_loaded_library(const char *requested_path,
                                       SyscallSiteVisitor visitor);

        static int scan_main_executable(SyscallSiteVisitor visitor);

        // maps 里存在 libart.so / libandroid_runtime.so 即为 Android Java 进程。
        static bool is_android_java_process();

        static int record_virtual_application_libraries(SyscallSiteVisitor visitor);

        // 标记某个 syscall 号需要被 svc 站点观察。必须在 svc 站点安装前调用。
        static void mark_syscall_intercepted(int syscall_number);
        static bool is_syscall_intercepted(int syscall_number);

        // 同一 syscall 号可注册多个观察者，重复注册忽略。表满返回 false。
        static bool register_svc_observer(int syscall_number, SvcObserver observer);

        static void dispatch_svc_observers(int syscall_number, void *site,
                                           DobbyRegisterContext *context);

        // 新应用 SO 加载完成（linker 可见）时的同步通知。回调跑在 dlopen 返回点
        // 所在的线程上：此时 linker 已发布该 so，而调用方才刚拿到句柄。
        // 回调里不要 dlopen、不要长时间阻塞。
        static bool register_library_load_observer(LibraryLoadObserver observer);

        // 安装加载入口观察点（kAllExecutiveMemSyscallHook 时一并装 mprotect 监听）。
        // 幂等；全部失败时允许重试。
        static int install_raw_syscall_hook();

        static void preload_init();

        // 具体 syscall 语义：每个 syscall 一个文件，装配点在 hooks.cpp。
        class Hooks
        {
        public:
            static void install_hooks();
            static int install_mprotect_hook();
            static bool mprotect_hook_installed();
            static void on_mprotect_syscall(void *site, DobbyRegisterContext *context);
        };
    };
} // namespace box

#endif // BOX_SYSCALL_H
