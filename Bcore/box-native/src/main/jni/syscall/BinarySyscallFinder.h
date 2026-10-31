#ifndef BINARY_SYSCALL_FINDER_H
#define BINARY_SYSCALL_FINDER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

        typedef uintptr_t addr_t;

        /*
         * 一段已经由调用方安全读入缓冲区的 AArch64 指令。
         *
         * 本模块不读进程内存：可执行页可能在扫描期间被 dlclose / mprotect，
         * 直接解引用会把进程带走。调用方先用 process_vm_readv 之类的手段拷进
         * 缓冲区，再交给这里扫描。
         *
         * base 是 insns[0] 对应的真实地址，回调收到真实地址（base + index * 4）。
         */
        typedef struct SvcCodeBuffer
        {
                const uint32_t *insns;
                size_t count;
                addr_t base;
        } SvcCodeBuffer;

        /*
         * 扫描 buffer 里的 [first, end) 条指令，逐条回调 svc #0。
         *
         * callback:
         *     path            来源，仅用于日志
         *     syscall_number  静态解出的号；-1 表示只能运行期看 x8
         *     instruction     svc #0 指令的真实地址
         *     userdata        调用方上下文
         *     返回 false 表示中止扫描。
         *
         * 返回 false 表示参数非法或被回调中止。
         */
        typedef bool (*SvcCallback)(const char *path, int syscall_number,
                                    void *instruction, void *userdata);

        bool search_syscall_buffer(const SvcCodeBuffer *buffer, size_t first, size_t end,
                                   const char *path, SvcCallback callback, void *userdata);

#ifdef __cplusplus
}
#endif

#endif // BINARY_SYSCALL_FINDER_H
