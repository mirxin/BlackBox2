#include "BinarySyscallFinder.h"

#include <atomic>
#include <climits>
#include <cstdlib>

#include "../log.h"

#if !defined(__aarch64__)
#error "BinarySyscallFinder only supports ARM64 / AArch64"
#endif

// ARM64 的 syscall 站点识别与 syscall number 静态解码。
//
// 只做一件事：在已确认可读的指令区间里找 `svc #0`，并尽量从紧邻的前序指令回溯出
// x8 的值。解不出来就报 -1，由运行期从 x8 读（应用内联 syscall / 间接调用）。
namespace
{

    constexpr uint32_t kSvc0 = 0xD4000001u; // AArch64 上只有 svc #0 进入内核
    constexpr int kLookback = 16;           // 正常 number 序列 ≤ 5 条指令

    enum : int
    {
        kMovZ = 1,
        kMovK = 2,
        kMovN = 3,
    };

    // movz / movk / movn 写 x8 或 w8 的编码。mask 覆盖到 hw 位，忽略 imm16 / Rd。
    struct MovForm
    {
        uint32_t mask;
        uint32_t value;
        int kind;
        bool wide; // x 寄存器
    };

    constexpr MovForm kMovForms[] = {
        {0xFFE0001Fu, 0xD2800008u, kMovZ, true},
        {0xFFE0001Fu, 0xF2800008u, kMovK, true},
        {0xFFE0001Fu, 0x92800008u, kMovN, true},
        {0xFFE0001Fu, 0x52800008u, kMovZ, false},
        {0xFFE0001Fu, 0x72800008u, kMovK, false},
        {0xFFE0001Fu, 0x12800008u, kMovN, false},
    };

    struct MovInsn
    {
        int kind = 0;
        uint32_t imm = 0;
        unsigned shift = 0;
        bool wide = true;
    };

    bool decode_mov(uint32_t insn, MovInsn *out)
    {
        for (const MovForm &form : kMovForms)
        {
            if ((insn & form.mask) != form.value)
                continue;
            const unsigned hw = (insn >> 21) & 3u;
            if (!form.wide && hw > 1u)
                return false; // w 寄存器没有 32/48 位移编码
            out->kind = form.kind;
            out->imm = (insn >> 5) & 0xFFFFu;
            out->shift = hw * 16u;
            out->wide = form.wide;
            return true;
        }
        return false;
    }

    constexpr struct
    {
        uint32_t mask;
        uint32_t value;
    } kControlFlow[] = {
        {0xFFFFFC1Fu, 0xD65F0000u}, // ret
        {0xFFFFFC1Fu, 0xD61F0000u}, // br
        {0xFFFFFC1Fu, 0xD63F0000u}, // blr
        {0x7C000000u, 0x14000000u}, // b / bl
        {0xFF000010u, 0x54000000u}, // b.cond
        {0x7F000000u, 0x34000000u}, // cbz / cbnz
        {0x7F000000u, 0x36000000u}, // tbz / tbnz
    };

    // 遇到控制流就停止回溯：跨分支后无法确认 x8 仍由线性 MOV 设置。
    bool is_control_flow(uint32_t insn)
    {
        for (const auto &pattern : kControlFlow)
        {
            if ((insn & pattern.mask) == pattern.value)
                return true;
        }
        return false;
    }

    // 函数内部站点用的终止指令表：只保留 ret / br / b。
    // bl 与 blr 调用后还会回来，b.cond / cbz / cbnz / tbz / tbnz 分支后还会落到
    // 下一条，都属于正常函数体，不能当成「函数在这里结束」。
    constexpr struct
    {
        uint32_t mask;
        uint32_t value;
    } kTerminator[] = {
        {0xFFFFFC1Fu, 0xD65F0000u}, // ret
        {0xFFFFFC1Fu, 0xD61F0000u}, // br
        {0x7C000000u, 0x14000000u}, // b / bl
    };

    // b / bl 共用一条掩码，这里单独排除 bl（bit31..26 == 100101，op 位 bit31）。
    bool is_branch_link(uint32_t insn)
    {
        return (insn & 0xFC000000u) == 0x94000000u;
    }

    bool is_terminator(uint32_t insn)
    {
        for (const auto &pattern : kTerminator)
        {
            if ((insn & pattern.mask) != pattern.value)
                continue;
            // 只有 b / bl 这一项需要再区分：bl 不是终止指令。
            if (pattern.value == 0x14000000u && is_branch_link(insn))
                return false;
            return true;
        }
        return false;
    }

    // 未知指令是否可能写 x8/w8（Rd，或 LDP/STP 的 Rt）。写 x8 就停止回溯，
    // 否则会把更早的 movz 误当成 syscall 号。
    bool may_write_x8(uint32_t insn)
    {
        return (insn & 0x1Fu) == 8u || ((insn >> 10) & 0x1Fu) == 8u;
    }

    // 从 svc 往前线性回溯 movz/movn/movk 组合。ldr/add 等间接形式返回 false。
    bool decode_syscall_number(const uint32_t *insns, size_t index, unsigned *out)
    {
        uint64_t value = 0;
        bool initialized = false;
        bool value_is_w = false;
        MovInsn movk[4];
        int movk_count = 0;

        for (int i = 0; i < kLookback && index > 0; ++i)
        {
            const uint32_t insn = insns[--index];
            if (insn == kSvc0 || is_control_flow(insn))
                break;

            MovInsn mov;
            if (!decode_mov(insn, &mov))
            {
                if (may_write_x8(insn))
                    break;
                continue;
            }
            if (mov.kind == kMovK)
            {
                // 先收集（近 → 远），最后统一回填。
                if (movk_count < 4)
                    movk[movk_count++] = mov;
                continue;
            }
            value = mov.kind == kMovZ ? (uint64_t)mov.imm << mov.shift
                                      : ~((uint64_t)mov.imm << mov.shift);
            value_is_w = !mov.wide;
            initialized = true;
            break;
        }

        if (!initialized)
            return false;

        for (int i = movk_count - 1; i >= 0; --i)
        {
            const uint64_t mask = 0xFFFFULL << movk[i].shift;
            value = (value & ~mask) | ((uint64_t)movk[i].imm << movk[i].shift);
            if (!movk[i].wide)
                value &= 0xFFFFFFFFULL; // 写 w 寄存器清零高 32 位
            value_is_w = !movk[i].wide;
        }
        if (value_is_w)
            value &= 0xFFFFFFFFULL;
        if (value > (uint64_t)INT_MAX)
            return false;

        *out = (unsigned)value;
        return true;
    }

    bool dump_enabled()
    {
        // 每个站点都会问一次，缓存 getenv 结果。
        static std::atomic<int> cached{-1};
        int state = cached.load(std::memory_order_relaxed);
        if (state < 0)
        {
            const char *value = getenv("BOX_VM_SYSCALL_DUMP");
            state = (value != nullptr && value[0] == '1') ? 1 : 0;
            cached.store(state, std::memory_order_relaxed);
        }
        return state == 1;
    }

    void dump_around(const SvcCodeBuffer *buffer, size_t index)
    {
        const addr_t site = buffer->base + index * sizeof(uint32_t);
        LOGW("========== SVC DUMP %p ==========", (void *)site);
        for (long offset = -16; offset <= 16; ++offset)
        {
            const long at = (long)index + offset;
            if (at < 0 || (size_t)at >= buffer->count)
                continue;
            LOGW("[%+3ld] %p : 0x%08x", offset,
                 (void *)(buffer->base + (size_t)at * sizeof(uint32_t)), buffer->insns[at]);
        }
        LOGW("========== END SVC DUMP ==========");
    }

} // namespace

extern "C" bool search_syscall_buffer(const SvcCodeBuffer *buffer, size_t first, size_t end,
                                      const char *path, SvcCallback callback, void *userdata)
{
    if (buffer == nullptr || buffer->insns == nullptr || callback == nullptr)
        return false;
    if (end > buffer->count)
        end = buffer->count;
    if (first >= end)
        return true;

    const bool dump = dump_enabled();

    for (size_t index = first; index < end; ++index)
    {
        if (buffer->insns[index] != kSvc0)
            continue;

        if (dump)
            dump_around(buffer, index);

        unsigned decoded = 0;
        const int number = decode_syscall_number(buffer->insns, index, &decoded)
                           ? (int)decoded
                           : -1;
        const addr_t site = buffer->base + index * sizeof(uint32_t);
        if (!callback(path, number, (void *)site, userdata))
            return false;
    }

    return true;
}

extern "C" bool is_control_flow_instruction(uint32_t insn)
{
    return is_control_flow(insn);
}

extern "C" bool is_function_terminator(uint32_t insn)
{
    return is_terminator(insn);
}

extern "C" bool is_short_function_head(const uint32_t head[4])
{
    if (head == nullptr)
        return true; // 读不到就当短函数处理，宁可不插桩
    // 前 3 条（下标 0..2，即 0/4/8 字节处）出现控制流，说明函数在 16 字节内结束，
    // Dobby 的 16 字节 patch 会吃掉相邻函数。
    for (int i = 0; i < 3; ++i)
    {
        if (is_control_flow(head[i]))
            return true;
    }
    return false;
}

extern "C" bool has_terminator_in_head(const uint32_t head[4])
{
    if (head == nullptr)
        return true; // 同上：读不到就不插桩
    // 函数内部站点：条件分支与调用都允许，只挡真正的出口。
    for (int i = 0; i < 3; ++i)
    {
        if (is_terminator(head[i]))
            return true;
    }
    return false;
}
