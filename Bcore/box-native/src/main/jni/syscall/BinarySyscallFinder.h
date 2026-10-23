#ifndef BINARY_SYSCALL_FINDER_H
#define BINARY_SYSCALL_FINDER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

        typedef uintptr_t addr_t;

        /*
         * 扫描一段内存中的 ARM64 syscall（svc #0）。
         *
         * 调用方必须保证 [begin, end) 落在可读内存里（通常来自 /proc/self/maps 的
         * 单条 r-x 映射，或 ELF PT_LOAD|PF_X ∩ maps 的交集）：本函数直接读内存，
         * 区间跨越不可读页会触发 SIGSEGV。高层封装见 syscall_scan.h 的
         * scan_memory_range()，它会在扫描前做可读性校验。
         *
         * callback:
         *
         *     path
         *         来源路径（仅用于日志）
         *
         *     syscall_number
         *         静态解码出的 syscall number；-1 表示静态无法确定（运行时看 x8）
         *
         *     instruction
         *         SVC #0 指令地址
         *
         *     返回 false 表示中止扫描。
         *
         * 返回 false 表示参数非法或被 callback 中止；返回 true 表示扫描完成。
         */
        bool search_memory_syscall(
            addr_t begin,
            addr_t end,
            const char *path,
            bool (*callback)(
                const char *,
                int,
                void *));

        /*
         * 判断 mapping 是否可作为扫描目标：必须同时可读、可执行。
         */
        bool has_code(
            const char *perm);

        /*
         * 扫描当前进程 /proc/self/maps 中所有可读可执行的 mapping。
         *
         * path:
         *
         *     NULL / ""
         *         扫描所有可执行 mappings
         *
         *     非空
         *         只扫描路径精确匹配的 mapping：含 '/' 时比较完整路径，
         *         不含 '/' 时比较 basename（" (deleted)" 后缀会被忽略）
         *
         * 返回 false 表示 /proc/self/maps 打不开或被 callback 中止。
         */
        bool findSyscalls(
            const char *path,
            bool (*callback)(
                const char *,
                int,
                void *));

#ifdef __cplusplus
}
#endif

#endif // BINARY_SYSCALL_FINDER_H
