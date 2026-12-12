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
        typedef struct box_syscall_code_buffer_t
        {
                const uint32_t *insns;
                size_t count;
                addr_t base;
        } box_syscall_code_buffer_t;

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
        typedef bool (*box_syscall_svc_callback_t)(const char *path, int syscall_number,
                                    void *instruction, void *userdata);

        bool box_syscall_search_buffer(const box_syscall_code_buffer_t *buffer, size_t first, size_t end,
                                   const char *path, box_syscall_svc_callback_t callback, void *userdata);

        /*
         * 单条指令是否为控制流（ret / br / blr / b / bl / b.cond / cbz / cbnz /
         * tbz / tbnz）。供上层判断「函数是否在 16 字节内就结束」。
         */
        bool box_syscall_is_control_flow_instruction(uint32_t insn);

        /*
         * 单条指令是否为「无条件转移、不再回落」的终止指令：ret / br / b。
         *
         * 与 box_syscall_is_control_flow_instruction 的区别：bl / blr（调用后继续）、
         * b.cond / cbz / cbnz / tbz / tbnz（条件分支，会落到下一条）都不算终止。
         * 判断函数入口用控制流是对的，但从函数内部某个 svc #0 站点往后看时，
         * 条件分支和调用都是函数体的正常组成，只有 ret / br / b 才真正结束代码。
         */
        bool box_syscall_is_function_terminator(uint32_t insn);

        /*
         * 判断 head[0..3]（目标地址起 4 条指令，共 16 字节）是否构成一个
         * 「短于 16 字节」的函数：前 3 条（下标 0..2）中任一为控制流，即说明
         * 函数体在 16 字节内结束，Dobby 的 16 字节 inline patch 会改写相邻
         * 函数，必须放弃插桩。
         *
         * 只应传给函数入口地址。svc 站点、调用返回点都在函数内部，用这个判据
         * 会把紧随 svc 的错误处理尾（cmn x0,#-4095; b.hi; ret）当成短函数，
         * 从而跳过绝大多数合法站点 —— 那种场景请用 box_syscall_has_terminator_in_head。
         *
         * 返回 true 表示函数过短，不应 instrument。
         */
        bool box_syscall_is_short_function_head(const uint32_t head[4]);

        /*
         * 同上，但只认无条件终止指令（ret / br / b），忽略调用与条件分支。
         * 用于函数内部站点（svc #0、调用返回点）：这 16 字节里出现终止指令，
         * 才说明 inline patch 会溢出到相邻函数。
         *
         * 返回 true 表示不应 instrument。
         */
        bool box_syscall_has_terminator_in_head(const uint32_t head[4]);

#ifdef __cplusplus
}
#endif

#endif // BINARY_SYSCALL_FINDER_H
