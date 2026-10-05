#include "BinarySyscallFinder.h"
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>
#include "../log.h"

#if !defined(__aarch64__)
#error "BinarySyscallFinder only supports ARM64 / AArch64"
#endif

typedef uintptr_t addr_t;

#define AARCH64_SVC_0 0xD4000001u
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

static inline bool is_svc_0(uint32_t insn) {
    return insn == AARCH64_SVC_0;
}

static inline bool is_movz_x8(uint32_t insn) {
    return (insn & MOVZ_X8_MASK) == MOVZ_X8_BASE;
}

static inline bool is_movk_x8(uint32_t insn) {
    return (insn & MOVK_X8_MASK) == MOVK_X8_BASE;
}

static inline bool is_movn_x8(uint32_t insn) {
    return (insn & MOVN_X8_MASK) == MOVN_X8_BASE;
}

static inline bool is_movz_w8(uint32_t insn) {
    return (insn & MOVZ_W8_MASK) == MOVZ_W8_BASE;
}

static inline bool is_movk_w8(uint32_t insn) {
    return (insn & MOVK_W8_MASK) == MOVK_W8_BASE;
}

static inline bool is_movn_w8(uint32_t insn) {
    return (insn & MOVN_W8_MASK) == MOVN_W8_BASE;
}

static bool decode_mov_x8(uint32_t insn, int *kind, uint32_t *imm, unsigned *shift, bool *is_w) {
    if (!kind || !imm || !shift || !is_w) return false;
    if (is_movz_x8(insn)) {
        *kind = 1;
        *is_w = false;
    } else if (is_movk_x8(insn)) {
        *kind = 2;
        *is_w = false;
    } else if (is_movn_x8(insn)) {
        *kind = 3;
        *is_w = false;
    } else if (is_movz_w8(insn)) {
        *kind = 1;
        *is_w = true;
    } else if (is_movk_w8(insn)) {
        *kind = 2;
        *is_w = true;
    } else if (is_movn_w8(insn)) {
        *kind = 3;
        *is_w = true;
    } else {
        return false;
    }
    *imm = (insn >> 5) & 0xFFFFu;
    *shift = ((insn >> 21) & 3u) * 16u;
    return true;
}

static inline bool is_ret(uint32_t insn) {
    return (insn & 0xFFFFFC1Fu) == 0xD65F0000u;
}

static inline bool is_br(uint32_t insn) {
    return (insn & 0xFFFFFC1Fu) == 0xD61F0000u;
}

static inline bool is_blr(uint32_t insn) {
    return (insn & 0xFFFFFC1Fu) == 0xD63F0000u;
}

static inline bool is_b_or_bl(uint32_t insn) {
    return (insn & 0x7C000000u) == 0x14000000u;
}

static inline bool is_b_cond(uint32_t insn) {
    return (insn & 0xFF000010u) == 0x54000000u;
}

static inline bool is_cbz_cbnz(uint32_t insn) {
    return (insn & 0x7F000000u) == 0x34000000u;
}

static inline bool is_tbz_tbnz(uint32_t insn) {
    return (insn & 0x7F000000u) == 0x36000000u;
}

static inline bool is_control_flow_boundary(uint32_t insn) {
    return is_ret(insn) || is_br(insn) || is_blr(insn) || is_b_or_bl(insn) || is_b_cond(insn) || is_cbz_cbnz(insn) || is_tbz_tbnz(insn);
}

struct MovKPart {
    uint32_t imm;
    unsigned shift;
    bool is_w;
};

static bool decode_syscall_number(const uint32_t *svc, const uint32_t *begin, unsigned *out_number) {
    if (!svc || !begin || !out_number || svc <= begin) return false;

    uint64_t value = 0;
    bool initialized = false;
    bool value_is_w = false;
    MovKPart movk_parts[4];
    int movk_count = 0;
    const uint32_t *p = svc;

    for (int i = 0; i < AARCH64_SYSCALL_LOOKBACK && p > begin; ++i) {
        --p;
        uint32_t insn = *p;
        if (is_control_flow_boundary(insn)) break;

        int kind = 0;
        uint32_t imm = 0;
        unsigned shift = 0;
        bool is_w = false;

        if (!decode_mov_x8(insn, &kind, &imm, &shift, &is_w)) continue;

        if (kind == 2) {
            if (movk_count < 4) {
                movk_parts[movk_count].imm = imm;
                movk_parts[movk_count].shift = shift;
                movk_parts[movk_count].is_w = is_w;
                ++movk_count;
            }
            continue;
        }

        if (kind == 1) {
            value = (uint64_t)imm << shift;
            value_is_w = is_w;
            initialized = true;
            break;
        }

        if (kind == 3) {
            value = ~((uint64_t)imm << shift);
            value_is_w = is_w;
            initialized = true;
            break;
        }
    }

    if (!initialized) return false;

    for (int i = 0; i < movk_count; ++i) {
        uint64_t mask = 0xFFFFULL << movk_parts[i].shift;
        value = (value & ~mask) | ((uint64_t)movk_parts[i].imm << movk_parts[i].shift);
        if (movk_parts[i].is_w) {
            value &= 0xFFFFFFFFULL;
            value_is_w = true;
        }
    }

    if (value_is_w) value &= 0xFFFFFFFFULL;
    if (value > UINT_MAX) return false;

    *out_number = (unsigned)value;
    return true;
}

static void dump_instructions_around(uintptr_t svc, uintptr_t begin, uintptr_t end) {
    LOGW("========== SVC DUMP %p ==========", (void *)svc);

    for (int i = 16; i >= 0; --i) {
        uintptr_t address = svc - (uintptr_t)i * sizeof(uint32_t);
        if (address < begin || address + sizeof(uint32_t) > end) continue;

        uint32_t insn = *reinterpret_cast<const uint32_t *>(address);
        LOGW("[%2d] %p : 0x%08x", i, (void *)address, insn);
    }

    LOGW("========== END SVC DUMP ==========");
}

#ifdef __cplusplus
extern "C" {
#endif

bool search_memory_syscall(uintptr_t start, uintptr_t end, const char *path, bool (*callback)(const char *, int, void *)) {
    if (start >= end || !callback) return false;

    start = (start + 3u) & ~((uintptr_t)3u);
    end &= ~((uintptr_t)3u);

    if (start >= end) return false;

    const uint32_t *begin = reinterpret_cast<const uint32_t *>(start);

    for (uintptr_t address = start; address + sizeof(uint32_t) <= end; address += sizeof(uint32_t)) {
        uint32_t insn = *reinterpret_cast<const uint32_t *>(address);
        if (!is_svc_0(insn)) continue;

        LOGW("found svc #0 at %p", (void *)address);
        dump_instructions_around(address, start, end);

        const uint32_t *svc = reinterpret_cast<const uint32_t *>(address);
        unsigned syscall_number = 0;
        bool decoded = decode_syscall_number(svc, begin, &syscall_number);

        if (decoded) {
            if (syscall_number > (unsigned)INT_MAX) {
                LOGW("syscall number too large at %p: %u", (void *)address, syscall_number);
                continue;
            }

            LOGW("decoded syscall at %p => %u", (void *)address, syscall_number);
            callback(path, (int)syscall_number, (void *)address);
        } else {
            /*
             * -1 表示 syscall number 无法静态确定。
             * 这种情况非常重要，例如：
             *
             *     ldr x8, [...]
             *     svc #0
             *
             * syscall number 是运行时从内存加载的。
             *
             * callback 必须允许这种 SVC 继续进入 runtime instrumentation。
             */
            LOGW("unable to decode syscall number before svc at %p; runtime syscall candidate", (void *)address);
            callback(path, -1, (void *)address);
        }
    }

    return true;
}

#ifdef __cplusplus
}
#endif

bool has_code(const char *perm) {
    if (!perm) return false;
    return strchr(perm, 'r') != NULL && strchr(perm, 'x') != NULL;
}

bool findSyscalls(const char *path, bool (*callback)(const char *, int, void *)) {
    if (!callback) return false;

    FILE *fp = fopen("/proc/self/maps", "r");
    if (!fp) {
        LOGE("unable to open /proc/self/maps");
        return false;
    }

    char line[PATH_MAX + 128];

    while (fgets(line, sizeof(line), fp) != NULL) {
        unsigned long start = 0;
        unsigned long end = 0;
        unsigned long offset = 0;
        unsigned long inode = 0;
        char perm[8] = {0};
        char dev[16] = {0};
        char name[PATH_MAX] = {0};

        int n = sscanf(line, "%lx-%lx %7s %lx %15s %lu %4095[^\n]", &start, &end, perm, &offset, dev, &inode, name);
        if (n < 6) continue;
        if (end <= start) continue;
        if (!has_code(perm)) continue;

        if (path && path[0] != '\0') {
            if (name[0] == '\0') continue;

            char *mapped_path = name;
            while (*mapped_path == ' ' || *mapped_path == '\t') ++mapped_path;

            if (strstr(mapped_path, path) == NULL) continue;
        }

        LOGD("scanning executable mapping %lx-%lx for %s", start, end, path ? path : "(all)");

        search_memory_syscall((addr_t)start, (addr_t)end, path, callback);
    }

    fclose(fp);
    return true;
}