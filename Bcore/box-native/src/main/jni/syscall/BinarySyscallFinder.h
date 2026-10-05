#ifndef BINARY_SYSCALL_FINDER_H
#define BINARY_SYSCALL_FINDER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uintptr_t addr_t;


/*
 * 扫描指定内存区域中的 ARM64 syscall。
 *
 * callback:
 *
 *     path
 *         ELF / mapping 路径
 *
 *     syscall_number
 *         syscall number
 *
 *     instruction
 *         SVC #0 指令地址
 */
// bool search_memory_syscall(
//         const char *path,
//         addr_t begin,
//         addr_t end,
//         bool (*callback)(
//                 const char *,
//                 int,
//                 void *));


/*
 * 判断 mapping 是否为 executable code。
 */
bool has_code(
        const char *perm);


/*
 * 扫描当前进程 /proc/self/maps。
 *
 * path:
 *
 *     NULL / ""
 *         扫描所有 executable mappings
 *
 *     非空
 *         只扫描 pathname 中包含 path 的 mapping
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

#endif