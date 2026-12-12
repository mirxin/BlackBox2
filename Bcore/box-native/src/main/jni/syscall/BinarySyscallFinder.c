#include "BinarySyscallFinder.h"

#include <limits.h>
#include <stdlib.h>

#include "../log.h"

#if !defined(__aarch64__)
#error "BinarySyscallFinder only supports ARM64 / AArch64"
#endif

// ARM64 的 syscall 站点识别与 syscall number 静态解码。
//
// 只做一件事：在已确认可读的指令区间里找 `svc #0`，并尽量从紧邻的前序指令回溯出
// x8 的值。解不出来就报 -1，由运行期从 x8 读（应用内联 syscall / 间接调用）。
//
// C: 旧文件只有一个无名 namespace，头文件早已是纯 C；这里把 namespace 内的常量与
//    辅助函数改成文件作用域 static（宏按 C_STYLE 用 BOX_SYSCALL_ 前缀，函数用
//    snake_case）。对外 5 个函数名保持不变（ABI）。

#define BOX_SYSCALL_SVC0 0xD4000001u  // AArch64 上只有 svc #0 进入内核
#define BOX_SYSCALL_LOOKBACK 16       // 正常 number 序列 <= 5 条指令

#define BOX_SYSCALL_MOV_Z 1
#define BOX_SYSCALL_MOV_K 2
#define BOX_SYSCALL_MOV_N 3

// movz / movk / movn 写 x8 或 w8 的编码。mask 覆盖到 hw 位，忽略 imm16 / Rd。
typedef struct box_syscall_mov_form {
    uint32_t mask;
    uint32_t value;
    int kind;
    bool wide;  // x 寄存器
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

// C: 旧结构的成员默认值是 kind = 0 / imm = 0 / shift = 0 / wide = true；C 里没有
//    成员默认值，构造点用 {0, 0, 0, true} 显式给出同样的初值（decode_mov 成功时
//    四个字段都会被赋值，初值只是为了避免「可能未初始化」的告警）。
static bool decode_mov(uint32_t insn, box_syscall_mov_insn_t *out) {
    for (size_t i = 0; i < sizeof(g_mov_forms) / sizeof(g_mov_forms[0]); ++i) {
        const box_syscall_mov_form_t *form = &g_mov_forms[i];
        if ((insn & form->mask) != form->value) {
            continue;
        }
        const unsigned hw = (insn >> 21) & 3u;
        if (!form->wide && hw > 1u) {
            return false;  // w 寄存器没有 32/48 位移编码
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
    {0xFFFFFC1Fu, 0xD65F0000u},  // ret
    {0xFFFFFC1Fu, 0xD61F0000u},  // br
    {0xFFFFFC1Fu, 0xD63F0000u},  // blr
    {0x7C000000u, 0x14000000u},  // b / bl
    {0xFF000010u, 0x54000000u},  // b.cond
    {0x7F000000u, 0x34000000u},  // cbz / cbnz
    {0x7F000000u, 0x36000000u},  // tbz / tbnz
};

// 遇到控制流就停止回溯：跨分支后无法确认 x8 仍由线性 MOV 设置。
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

// 函数内部站点用的终止指令表：只保留 ret / br / b。
// bl 与 blr 调用后还会回来，b.cond / cbz / cbnz / tbz / tbnz 分支后还会落到
// 下一条，都属于正常函数体，不能当成「函数在这里结束」。
static const box_syscall_branch_form_t g_terminator_forms[] = {
    {0xFFFFFC1Fu, 0xD65F0000u},  // ret
    {0xFFFFFC1Fu, 0xD61F0000u},  // br
    {0x7C000000u, 0x14000000u},  // b / bl
};

// b / bl 共用一条掩码，这里单独排除 bl（bit31..26 == 100101，op 位 bit31）。
static bool is_branch_link(uint32_t insn) {
    return (insn & 0xFC000000u) == 0x94000000u;
}

static bool is_terminator(uint32_t insn) {
    for (size_t i = 0; i < sizeof(g_terminator_forms) / sizeof(g_terminator_forms[0]); ++i) {
        const box_syscall_branch_form_t *pattern = &g_terminator_forms[i];
        if ((insn & pattern->mask) != pattern->value) {
            continue;
        }
        // 只有 b / bl 这一项需要再区分：bl 不是终止指令。
        if (pattern->value == 0x14000000u && is_branch_link(insn)) {
            return false;
        }
        return true;
    }
    return false;
}

// 未知指令是否可能写 x8/w8（Rd，或 LDP/STP 的 Rt）。写 x8 就停止回溯，
// 否则会把更早的 movz 误当成 syscall 号。
static bool may_write_x8(uint32_t insn) {
    return (insn & 0x1Fu) == 8u || ((insn >> 10) & 0x1Fu) == 8u;
}

// 从 svc 往前线性回溯 movz/movn/movk 组合。ldr/add 等间接形式返回 false。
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
            // 先收集（近 → 远），最后统一回填。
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
            value &= 0xFFFFFFFFULL;  // 写 w 寄存器清零高 32 位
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
        return true;  // 读不到就当短函数处理，宁可不插桩
    }
    // 前 3 条（下标 0..2，即 0/4/8 字节处）出现控制流，说明函数在 16 字节内结束，
    // Dobby 的 16 字节 patch 会吃掉相邻函数。
    for (int i = 0; i < 3; ++i) {
        if (is_control_flow(head[i])) {
            return true;
        }
    }
    return false;
}

bool box_syscall_has_terminator_in_head(const uint32_t head[4]) {
    if (head == NULL) {
        return true;  // 同上：读不到就不插桩
    }
    // 函数内部站点：条件分支与调用都允许，只挡真正的出口。
    for (int i = 0; i < 3; ++i) {
        if (is_terminator(head[i])) {
            return true;
        }
    }
    return false;
}
