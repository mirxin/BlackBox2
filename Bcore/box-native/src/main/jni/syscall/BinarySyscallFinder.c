#include "BinarySyscallFinder.h"

#include <limits.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../log.h"

#if !defined(__aarch64__)
#error "BinarySyscallFinder only supports ARM64 / AArch64"
#endif

// Linux AArch64 上只有 svc #0 进入 syscall；其他 immediate 未定义/保留。
#define AARCH64_SVC_0 0xD4000001u
// 向前回溯的最大指令数。正常 syscall number 序列 ≤ 5 条，16 足够。
#define AARCH64_SYSCALL_LOOKBACK 16

#define MOVZ_X8_MASK 0xFFE0001Fu
#define MOVZ_X8_BASE 0xD2800008u
#define MOVK_X8_MASK 0xFFE0001Fu
#define MOVK_X8_BASE 0xF2800008u
#define MOVN_X8_MASK 0xFFE0001Fu
#define MOVN_X8_BASE 0x92800008u
#define MOVZ_W8_MASK 0xFFE0001Fu
#define MOVZ_W8_BASE 0x52800008u
#define MOVK_W8_MASK 0xFFE0001Fu
#define MOVK_W8_BASE 0x72800008u
#define MOVN_W8_MASK 0xFFE0001Fu
#define MOVN_W8_BASE 0x12800008u

static inline bool is_svc_0(uint32_t insn)
{
    return insn == AARCH64_SVC_0;
}

static inline bool is_movz_x8(uint32_t insn)
{
    return (insn & MOVZ_X8_MASK) == MOVZ_X8_BASE;
}

static inline bool is_movk_x8(uint32_t insn)
{
    return (insn & MOVK_X8_MASK) == MOVK_X8_BASE;
}

static inline bool is_movn_x8(uint32_t insn)
{
    return (insn & MOVN_X8_MASK) == MOVN_X8_BASE;
}

static inline bool is_movz_w8(uint32_t insn)
{
    return (insn & MOVZ_W8_MASK) == MOVZ_W8_BASE;
}

static inline bool is_movk_w8(uint32_t insn)
{
    return (insn & MOVK_W8_MASK) == MOVK_W8_BASE;
}

static inline bool is_movn_w8(uint32_t insn)
{
    return (insn & MOVN_W8_MASK) == MOVN_W8_BASE;
}

// kind: 1=movz, 2=movk, 3=movn
static bool decode_mov_x8(uint32_t insn, int *kind, uint32_t *imm, unsigned *shift,
                          bool *is_w)
{
    if (!kind || !imm || !shift || !is_w)
        return false;
    if (is_movz_x8(insn))
    {
        *kind = 1;
        *is_w = false;
    }
    else if (is_movk_x8(insn))
    {
        *kind = 2;
        *is_w = false;
    }
    else if (is_movn_x8(insn))
    {
        *kind = 3;
        *is_w = false;
    }
    else if (is_movz_w8(insn))
    {
        *kind = 1;
        *is_w = true;
    }
    else if (is_movk_w8(insn))
    {
        *kind = 2;
        *is_w = true;
    }
    else if (is_movn_w8(insn))
    {
        *kind = 3;
        *is_w = true;
    }
    else
    {
        return false;
    }
    *imm = (insn >> 5) & 0xFFFFu;
    // w 寄存器 hw 只用 bit21（shift 0/16）；x 寄存器 hw 用 bit22:21（shift 0/16/32/48）。
    const unsigned hw = (insn >> 21) & 3u;
    if (*is_w && hw > 1u)
    {
        return false; // w 寄存器没有 shift 32/48 的编码，视为无法解码
    }
    *shift = hw * 16u;
    return true;
}

static inline bool is_ret(uint32_t insn)
{
    return (insn & 0xFFFFFC1Fu) == 0xD65F0000u;
}

static inline bool is_br(uint32_t insn)
{
    return (insn & 0xFFFFFC1Fu) == 0xD61F0000u;
}

static inline bool is_blr(uint32_t insn)
{
    return (insn & 0xFFFFFC1Fu) == 0xD63F0000u;
}

static inline bool is_b_or_bl(uint32_t insn)
{
    return (insn & 0x7C000000u) == 0x14000000u;
}

static inline bool is_b_cond(uint32_t insn)
{
    return (insn & 0xFF000010u) == 0x54000000u;
}

static inline bool is_cbz_cbnz(uint32_t insn)
{
    return (insn & 0x7F000000u) == 0x34000000u;
}

static inline bool is_tbz_tbnz(uint32_t insn)
{
    return (insn & 0x7F000000u) == 0x36000000u;
}

static inline bool is_control_flow_boundary(uint32_t insn)
{
    // 遇到控制流就停止回溯，保守但安全：无法确认 x8 在跨分支后仍由线性 MOV 设置。
    return is_ret(insn) || is_br(insn) || is_blr(insn) || is_b_or_bl(insn) ||
           is_b_cond(insn) || is_cbz_cbnz(insn) || is_tbz_tbnz(insn);
}

// 保守判断一条“不认识的指令”是否可能写 x8 / w8。
//
// 例子：movz x8, #1 ; ldr x8, [x0] ; svc #0 —— 如果跳过 ldr 继续往前找，
// 会把 movz 的 1 当成 syscall number，从而漏掉真正的 runtime syscall。
// 因此只要一条未知指令的 Rd / Rt（bits 4:0，LDP/STP 还有 bits 14:10）是 8，
// 就停止回溯，让调用方按 -1 处理（多 instrument 一条指令，但不会漏 hook）。
static inline bool may_write_x8(uint32_t insn)
{
    return (insn & 0x1Fu) == 8u || ((insn >> 10) & 0x1Fu) == 8u;
}

typedef struct MovKPart
{
    uint32_t imm;
    unsigned shift;
    bool is_w;
} MovKPart;

// 从 svc 往前回溯，尝试静态解码 x8（syscall number）。
// 支持：movz/movn/movk 组合。
// 不支持：ldr x8, [...]、add x8, ...、adr/adrp + ldr 等间接/运算形式，
//        此时返回 false，由调用方以 -1 回调，交给 runtime instrumentation。
static bool decode_syscall_number(const uint32_t *svc, const uint32_t *begin,
                                  unsigned *out_number)
{
    if (!svc || !begin || !out_number || svc <= begin)
        return false;

    uint64_t value = 0;
    bool initialized = false;
    bool value_is_w = false;
    MovKPart movk_parts[4];
    int movk_count = 0;
    const uint32_t *p = svc;

    for (int i = 0; i < AARCH64_SYSCALL_LOOKBACK && p > begin; ++i)
    {
        --p;
        const uint32_t insn = *p;

        // 前一条也是 syscall：不跨过它推理 x8。
        if (is_svc_0(insn))
            break;
        if (is_control_flow_boundary(insn))
            break;

        int kind = 0;
        uint32_t imm = 0;
        unsigned shift = 0;
        bool is_w = false;

        if (!decode_mov_x8(insn, &kind, &imm, &shift, &is_w))
        {
            if (may_write_x8(insn))
                break;
            continue;
        }

        if (kind == 2)
        {
            // movk：从近到远收集，稍后反序应用。
            if (movk_count < 4)
            {
                movk_parts[movk_count].imm = imm;
                movk_parts[movk_count].shift = shift;
                movk_parts[movk_count].is_w = is_w;
                ++movk_count;
            }
            continue;
        }

        if (kind == 1)
        {
            value = (uint64_t)imm << shift;
            value_is_w = is_w;
            initialized = true;
            break;
        }

        if (kind == 3)
        {
            value = ~((uint64_t)imm << shift);
            value_is_w = is_w;
            initialized = true;
            break;
        }
    }

    if (!initialized)
        return false;

    // 按实际执行顺序（最早 → 最近）应用 movk：
    // movk_parts[movk_count-1] 是离 svc 最远的（最早执行）。
    // 每个 movk 都是对 x8 的一次写，最后一次写的宽度决定 value_is_w。
    for (int i = movk_count - 1; i >= 0; --i)
    {
        const uint64_t mask = 0xFFFFULL << movk_parts[i].shift;
        value = (value & ~mask) | ((uint64_t)movk_parts[i].imm << movk_parts[i].shift);
        if (movk_parts[i].is_w)
        {
            // 写 w 寄存器会清零高 32 位。
            value &= 0xFFFFFFFFULL;
        }
        value_is_w = movk_parts[i].is_w;
    }

    // 兜底：若最终宽度是 w，确保高 32 位为 0。
    if (value_is_w)
        value &= 0xFFFFFFFFULL;
    if (value > (uint64_t)INT_MAX)
        return false;

    *out_number = (unsigned)value;
    return true;
}

static bool dump_instructions_enabled(void)
{
    // 用 C11 原子代替 C++ 的“函数内 static 线程安全初始化”：扫描时每个站点都会问一次，
    // 缓存结果即可，不重复 getenv。
    static _Atomic int cached = -1;
    int state = atomic_load_explicit(&cached, memory_order_relaxed);
    if (state < 0)
    {
        const char *value = getenv("BOX_VM_SYSCALL_DUMP");
        state = (value != NULL && value[0] == '1') ? 1 : 0;
        atomic_store_explicit(&cached, state, memory_order_relaxed);
    }
    return state == 1;
}

static void dump_instructions_around(uintptr_t svc, uintptr_t begin, uintptr_t end)
{
    LOGW("========== SVC DUMP %p ==========", (void *)svc);

    for (int i = 16; i >= 0; --i)
    {
        const uintptr_t offset = (uintptr_t)i * sizeof(uint32_t);
        if (svc < begin || svc - begin < offset)
            continue;
        const uintptr_t address = svc - offset;
        if (address < begin || end - address < sizeof(uint32_t))
            continue;

        const uint32_t insn = *(const uint32_t *)(uintptr_t)address;
        LOGW("[%2d] %p : 0x%08x", i, (void *)address, insn);
    }

    LOGW("========== END SVC DUMP ==========");
}

#ifdef __cplusplus
extern "C"
{
#endif

    bool search_memory_syscall(addr_t begin, addr_t end, const char *path,
                               bool (*callback)(const char *, int, void *))
    {
        if (callback == NULL)
            return false;
        if (begin >= end)
            return true;

        // 只扫描 4 字节对齐的指令；区间两端向内取整。
        if (begin > (addr_t)-4)
            return true; // 地址溢出，视为没有可扫描内容
        begin = (begin + 3u) & ~((addr_t)3u);
        end &= ~((addr_t)3u);

        if (begin >= end)
            return true;

        const uint32_t *base = (const uint32_t *)(uintptr_t)begin;

        for (addr_t address = begin; address < end; address += sizeof(uint32_t))
        {
            const uint32_t insn = *(const uint32_t *)(uintptr_t)address;
            if (!is_svc_0(insn))
                continue;

            if (dump_instructions_enabled())
            {
                dump_instructions_around(address, begin, end);
            }

            /*
             * -1 表示 syscall number 无法静态确定，例如：
             *
             *     ldr x8, [...]
             *     svc #0
             *
             * callback 必须允许这种 SVC 继续进入 runtime instrumentation。
             */
            int reported_number = -1;
            unsigned decoded_number = 0;
            if (decode_syscall_number((const uint32_t *)(uintptr_t)address, base,
                                      &decoded_number))
            {
                reported_number = (int)decoded_number;
            }

            if (!callback(path, reported_number, (void *)address))
            {
                return false; // 被 callback 中止
            }
        }

        return true;
    }

#ifdef __cplusplus
}
#endif

// 扫描必须能读取指令，因此要求 r+x（Linux 上正常代码段是 r-xp；
// 极罕见的 --xp 映射无法直接读，本扫描器不支持，会跳过）。
bool has_code(const char *perm)
{
    if (!perm)
        return false;
    return strchr(perm, 'r') != NULL && strchr(perm, 'x') != NULL;
}

// 去掉 maps 路径的 " (deleted)" 后缀（原地修改）。
static void strip_deleted_suffix_inplace(char *path)
{
    if (path == NULL)
        return;
    static const char kSuffix[] = " (deleted)";
    const size_t suffix_len = sizeof(kSuffix) - 1;
    const size_t len = strlen(path);
    if (len > suffix_len && strcmp(path + len - suffix_len, kSuffix) == 0)
    {
        path[len - suffix_len] = '\0';
    }
}

// 精确路径匹配：
// - wanted 为空 → 匹配所有（findSyscalls 的“扫全部 code 段”语义）。
// - wanted 含 '/' → 完整路径比较。
// - wanted 不含 '/' → 比较 mapped 的 basename。
static bool path_matches(const char *mapped, const char *wanted)
{
    if (wanted == NULL || wanted[0] == '\0')
        return true;
    if (strcmp(mapped, wanted) == 0)
        return true;
    if (strchr(wanted, '/') == NULL)
    {
        const char *base = strrchr(mapped, '/');
        base = (base != NULL) ? base + 1 : mapped;
        return strcmp(base, wanted) == 0;
    }
    return false;
}

bool findSyscalls(const char *path, bool (*callback)(const char *, int, void *))
{
    if (!callback)
        return false;

    FILE *fp = fopen("/proc/self/maps", "r");
    if (!fp)
    {
        LOGE("unable to open /proc/self/maps");
        return false;
    }

#if PATH_MAX != 4096
#error "findSyscalls sscanf format assumes PATH_MAX == 4096"
#endif

    char line[PATH_MAX + 128];

    while (fgets(line, sizeof(line), fp) != NULL)
    {
        unsigned long start = 0;
        unsigned long end = 0;
        unsigned long offset = 0;
        unsigned long inode = 0;
        char perm[8] = {0};
        char dev[16] = {0};
        char name[PATH_MAX] = {0};

        const int n = sscanf(line, "%lx-%lx %7s %lx %15s %lu %4095[^\n]",
                             &start, &end, perm, &offset, dev, &inode, name);
        if (n < 6)
            continue;
        if (end <= start)
            continue;
        if (!has_code(perm))
            continue;

        if (path != NULL && path[0] != '\0')
        {
            char *mapped_path = name;
            while (*mapped_path == ' ' || *mapped_path == '\t')
                ++mapped_path;
            strip_deleted_suffix_inplace(mapped_path);

            if (!path_matches(mapped_path, path))
                continue;
        }

        if (!search_memory_syscall((addr_t)start, (addr_t)end, path, callback))
        {
            // callback 中止：停止整个扫描。
            fclose(fp);
            return false;
        }
    }

    fclose(fp);
    return true;
}
