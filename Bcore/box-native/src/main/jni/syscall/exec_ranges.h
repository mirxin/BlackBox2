#ifndef BOX_SYSCALL_EXEC_RANGES_H
#define BOX_SYSCALL_EXEC_RANGES_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

// “当前确实可执行”的内存区间定位。
//
// 目标：只扫描现在就能读到、且确实带执行权限的代码内存，而不是按文件全段扫描。
// 做法：ELF PT_LOAD|PF_X 段 ∩ /proc/self/maps 中带 r+x 的 mapping。
//
// 关键约束：调用方拿到的区间一定来自 maps，因此可以直接读取，不会因为
// “文件里是代码、当前被 mprotect 成不可读”而触发 SIGSEGV。拿不到 maps 时
// 本层选择不扫描，而不是退回到纯 ELF 段（旧实现的兜底会让扫描器读不可读页）。
namespace box::syscall_hook
{

    struct ExecRange
    {
        uintptr_t start = 0;
        uintptr_t end = 0;
    };

    bool ranges_overlap(uintptr_t a_start, uintptr_t a_end,
                        uintptr_t b_start, uintptr_t b_end);

    // 收集 file_path 在 maps 中当前可读且可执行的 [start, end)。
    // 用完整路径（去掉 "(deleted)"）精确匹配，避免同名 SO 误伤。
    // 返回 false 表示 /proc/self/maps 打不开（此时 out 不会被修改）。
    bool collect_exec_maps_ranges(const std::string &file_path,
                                  std::vector<ExecRange> *out);

    // 把 ELF PT_LOAD|PF_X 段与 maps 的 r+x 映射取交集。
    // phdr 用 const void* 传入，避免头文件把 <link.h> / ElfW 暴露给调用方。
    // 路径必须能在 maps 里找到可执行映射，否则 out 保持为空（不扫描）。
    void collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                 const void *phdr, size_t phnum,
                                 std::vector<ExecRange> *out);

    // 在 dl_iterate_phdr 里定位一个已加载的 SO，并返回其可执行区间。
    //
    // 匹配顺序：完整路径 → basename（仅当唯一）→ 纯 maps 的 r+x 区间兜底。
    // 这样即使 linker 报告的 dlpi_name 与 maps 里的路径不一致（相对路径、软链接），
    // 也不会漏掉已经映射的代码。
    bool collect_loaded_library_ranges(const std::string &path,
                                       std::vector<ExecRange> *out);

    // 只问“这个库是否已经被 linker 收编”，不解析段、不读 maps、不打日志。
    //
    // dl_iterate_phdr 需要 linker 锁：加载线程还卡在 dlopen 里时这里会被挡住，
    // 返回时这次加载已经结束（映射、重定位、构造器都已完成）。因此它既能当
    // “库已就绪”的判据，也天然是一个安全点——可以每 2ms 轮询一次，不会刷日志。
    bool is_library_linked(const std::string &path);

    // 定位当前进程的 main executable 并返回其可执行区间。
    // 返回 false 表示 main executable 是系统程序（app_process / linker64 等），
    // 不属于“直接启动的应用 ELF”，不应扫描。
    bool collect_main_executable_ranges(std::string *path,
                                        std::vector<ExecRange> *out);

} // namespace box::syscall

#endif // BOX_SYSCALL_EXEC_RANGES_H
