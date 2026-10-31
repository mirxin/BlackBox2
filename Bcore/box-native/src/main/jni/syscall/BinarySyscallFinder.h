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
         * 扫描 [begin, end) 里的 svc #0，逐条回调。调用方必须保证区间可读：
         * 本函数直接读内存，跨到不可读页会 SIGSEGV（区间来自 maps 时满足该前提）。
         *
         * callback:
         *     path            来源，仅用于日志
         *     syscall_number  静态解出的号；-1 表示只能运行期看 x8
         *     instruction     svc #0 指令地址
         *     userdata        调用方上下文
         *     返回 false 表示中止扫描。
         *
         * 返回 false 表示参数非法或被回调中止。
         */
        typedef bool (*SvcCallback)(const char *path, int syscall_number,
                                    void *instruction, void *userdata);

        bool search_memory_syscall(addr_t begin, addr_t end, const char *path,
                                   SvcCallback callback, void *userdata);

#ifdef __cplusplus
}
#endif

#endif // BINARY_SYSCALL_FINDER_H
