/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "BinarySyscallFinder.h"

#include <limits.h>
#include <stdlib.h>

#include "../log.h"

#if !defined(__aarch64__)
#error "BinarySyscallFinder only supports ARM64 / AArch64"
#endif

#define BOX_SYSCALL_SVC0 0xD4000001u
#define BOX_SYSCALL_LOOKBACK 16

#define BOX_SYSCALL_MOV_Z 1
#define BOX_SYSCALL_MOV_K 2
#define BOX_SYSCALL_MOV_N 3

typedef struct box_syscall_mov_form {
    uint32_t mask;
    uint32_t value;
    int kind;
    bool wide;
} box_syscall_mov_form_t;

static const box_syscall_mov_form_t g_mov_forms[] = {
    {0xFFE0001Fu, 0xD2800008u, BOX_SYSCALL_MOV_Z, true},
    {0xFFE0001Fu, 0xF2800008u, BOX_SYSCALL_MOV_K, true},
    {0xFFE0001Fu, 0x92800008u, BOX_SYSCALL_MOV_N, true},
    {0xFFE0001Fu, 0x52800008u, BOX_SYSCALL_MOV_Z, false},
    {0xFFE0001Fu, 0x72800008u, BOX_SYSCALL_MOV_K, false},
    {0xFFE0001Fu, 0x12800008u, BOX_SYSCALL_MOV_N, false},
};

typedef struct box_syscall_mov_insn {
    int kind;
    uint32_t imm;
    unsigned shift;
    bool wide;
} box_syscall_mov_insn_t;

static bool decode_mov(uint32_t insn, box_syscall_mov_insn_t *out) {
    for (size_t i = 0; i < sizeof(g_mov_forms) / sizeof(g_mov_forms[0]); ++i) {
        const box_syscall_mov_form_t *form = &g_mov_forms[i];
        if ((insn & form->mask) != form->value) {
            continue;
        }
        const unsigned hw = (insn >> 21) & 3u;
        if (!form->wide && hw > 1u) {
            return false;
        }
        out->kind = form->kind;
        out->imm = (insn >> 5) & 0xFFFFu;
        out->shift = hw * 16u;
        out->wide = form->wide;
        return true;
    }
    return false;
}

typedef struct box_syscall_branch_form {
    uint32_t mask;
    uint32_t value;
} box_syscall_branch_form_t;

static const box_syscall_branch_form_t g_control_flow_forms[] = {
    {0xFFFFFC1Fu, 0xD65F0000u},
    {0xFFFFFC1Fu, 0xD61F0000u},
    {0xFFFFFC1Fu, 0xD63F0000u},
    {0x7C000000u, 0x14000000u},
    {0xFF000010u, 0x54000000u},
    {0x7F000000u, 0x34000000u},
    {0x7F000000u, 0x36000000u},
};

static bool is_control_flow(uint32_t insn) {
    for (size_t i = 0; i < sizeof(g_control_flow_forms) / sizeof(g_control_flow_forms[0]);
         ++i) {
        const box_syscall_branch_form_t *pattern = &g_control_flow_forms[i];
        if ((insn & pattern->mask) == pattern->value) {
            return true;
        }
    }
    return false;
}

static const box_syscall_branch_form_t g_terminator_forms[] = {
    {0xFFFFFC1Fu, 0xD65F0000u},
    {0xFFFFFC1Fu, 0xD61F0000u},
    {0x7C000000u, 0x14000000u},
};

static bool is_branch_link(uint32_t insn) {
    return (insn & 0xFC000000u) == 0x94000000u;
}

static bool is_terminator(uint32_t insn) {
    for (size_t i = 0; i < sizeof(g_terminator_forms) / sizeof(g_terminator_forms[0]); ++i) {
        const box_syscall_branch_form_t *pattern = &g_terminator_forms[i];
        if ((insn & pattern->mask) != pattern->value) {
            continue;
        }
        if (pattern->value == 0x14000000u && is_branch_link(insn)) {
            return false;
        }
        return true;
    }
    return false;
}

static bool may_write_x8(uint32_t insn) {
    return (insn & 0x1Fu) == 8u || ((insn >> 10) & 0x1Fu) == 8u;
}

static bool decode_syscall_number(const uint32_t *insns, size_t index, unsigned *out) {
    uint64_t value = 0;
    bool initialized = false;
    bool value_is_w = false;
    box_syscall_mov_insn_t movk[4];
    int movk_count = 0;

    for (int i = 0; i < BOX_SYSCALL_LOOKBACK && index > 0; ++i) {
        const uint32_t insn = insns[--index];
        if (insn == BOX_SYSCALL_SVC0 || is_control_flow(insn)) {
            break;
        }

        box_syscall_mov_insn_t mov = {0, 0, 0, true};
        if (!decode_mov(insn, &mov)) {
            if (may_write_x8(insn)) {
                break;
            }
            continue;
        }
        if (mov.kind == BOX_SYSCALL_MOV_K) {
            if (movk_count < 4) {
                movk[movk_count++] = mov;
            }
            continue;
        }
        value = mov.kind == BOX_SYSCALL_MOV_Z ? (uint64_t)mov.imm << mov.shift
                                             : ~((uint64_t)mov.imm << mov.shift);
        value_is_w = !mov.wide;
        initialized = true;
        break;
    }

    if (!initialized) {
        return false;
    }

    for (int i = movk_count - 1; i >= 0; --i) {
        const uint64_t mask = 0xFFFFULL << movk[i].shift;
        value = (value & ~mask) | ((uint64_t)movk[i].imm << movk[i].shift);
        if (!movk[i].wide) {
            value &= 0xFFFFFFFFULL;
        }
        value_is_w = !movk[i].wide;
    }
    if (value_is_w) {
        value &= 0xFFFFFFFFULL;
    }
    if (value > (uint64_t)INT_MAX) {
        return false;
    }

    *out = (unsigned)value;
    return true;
}

bool box_syscall_search_buffer(const box_syscall_code_buffer_t *buffer, size_t first, size_t end,
                           const char *path, box_syscall_svc_callback_t callback, void *userdata) {
    if (buffer == NULL || buffer->insns == NULL || callback == NULL) {
        return false;
    }
    if (end > buffer->count) {
        end = buffer->count;
    }
    if (first >= end) {
        return true;
    }

    for (size_t index = first; index < end; ++index) {
        if (buffer->insns[index] != BOX_SYSCALL_SVC0) {
            continue;
        }

        unsigned decoded = 0;
        const int number =
                decode_syscall_number(buffer->insns, index, &decoded) ? (int)decoded : -1;
        const addr_t site = buffer->base + index * sizeof(uint32_t);
        if (!callback(path, number, (void *)site, userdata)) {
            return false;
        }
    }

    return true;
}

bool box_syscall_is_control_flow_instruction(uint32_t insn) {
    return is_control_flow(insn);
}

bool box_syscall_is_function_terminator(uint32_t insn) {
    return is_terminator(insn);
}

bool box_syscall_is_short_function_head(const uint32_t head[4]) {
    if (head == NULL) {
        return true;
    }
    for (int i = 0; i < 3; ++i) {
        if (is_control_flow(head[i])) {
            return true;
        }
    }
    return false;
}

bool box_syscall_has_terminator_in_head(const uint32_t head[4]) {
    if (head == NULL) {
        return true;
    }
    for (int i = 0; i < 3; ++i) {
        if (is_terminator(head[i])) {
            return true;
        }
    }
    return false;
}
