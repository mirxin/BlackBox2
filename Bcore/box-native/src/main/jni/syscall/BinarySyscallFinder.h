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

        typedef struct box_syscall_code_buffer_t
        {
                const uint32_t *insns;
                size_t count;
                addr_t base;
        } box_syscall_code_buffer_t;

        typedef bool (*box_syscall_svc_callback_t)(const char *path, int syscall_number,
                                    void *instruction, void *userdata);

        bool box_syscall_search_buffer(const box_syscall_code_buffer_t *buffer, size_t first, size_t end,
                                   const char *path, box_syscall_svc_callback_t callback, void *userdata);

        bool box_syscall_is_control_flow_instruction(uint32_t insn);

        bool box_syscall_is_function_terminator(uint32_t insn);

        bool box_syscall_is_short_function_head(const uint32_t head[4]);

        bool box_syscall_has_terminator_in_head(const uint32_t head[4]);

#ifdef __cplusplus
}
#endif

#endif // BINARY_SYSCALL_FINDER_H
