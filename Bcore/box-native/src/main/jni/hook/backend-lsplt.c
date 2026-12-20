#include "hook/backends.h"

#include <elf.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/types.h>

#include "config/config.h"
#include "hook/lsplt_bridge.h"
#include "log.h"
#include "syscall/syscall.h"

#define BOX_HOOK_LSPLT_MAX_HOOKS 256
#define BOX_HOOK_LSPLT_MAX_ELVES 512
#define BOX_HOOK_LSPLT_MAX_SKIPPED 128
#define BOX_HOOK_LSPLT_MAX_LOADS 32
#define BOX_HOOK_LSPLT_MAX_RANGES 24
#define BOX_HOOK_LSPLT_MAX_DYNAMIC 4096
#define BOX_HOOK_LSPLT_MAX_SYMBOLS (1u << 20)
#define BOX_HOOK_SYMBOL_TABLE_SIZE 512
#define BOX_HOOK_SYMBOL_NAME_MAX 255
#define LSPLT_BITMAP_WORDS ((BOX_HOOK_LSPLT_MAX_HOOKS + 63) / 64)

typedef struct box_hook_pending_hook {
    char symbol[BOX_HOOK_SYMBOL_NAME_MAX + 1];
    void *replacement;
} box_hook_pending_hook_t;

typedef struct box_hook_vaddr_range {
    uintptr_t start;
    uintptr_t end;
} box_hook_vaddr_range_t;

typedef struct box_hook_known_elf {
    dev_t dev;
    ino_t inode;
    uintptr_t start;
    uintptr_t header_size;
    uint64_t registered[LSPLT_BITMAP_WORDS];
    uint64_t pending[LSPLT_BITMAP_WORDS];
    box_hook_vaddr_range_t ranges[BOX_HOOK_LSPLT_MAX_RANGES];
    int range_count;
    bool ranges_overflow;
    bool validated;
    bool seen;
} box_hook_known_elf_t;

typedef struct box_hook_elf_layout {
    const box_hook_known_elf_t *elf;
    uintptr_t bias;
    box_hook_vaddr_range_t loads[BOX_HOOK_LSPLT_MAX_LOADS];
    int load_count;
    uintptr_t dynamic_addr;
    uintptr_t dynamic_size;
} box_hook_elf_layout_t;

typedef struct box_hook_skipped_elf {
    dev_t dev;
    ino_t inode;
} box_hook_skipped_elf_t;

typedef void (*box_hook_symbol_visitor_t)(const char *name, void *context);

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static box_hook_pending_hook_t g_hooks[BOX_HOOK_LSPLT_MAX_HOOKS];
static int g_hook_count = 0;
static box_hook_known_elf_t g_elves[BOX_HOOK_LSPLT_MAX_ELVES];
static int g_elf_count = 0;
static box_hook_skipped_elf_t g_skipped[BOX_HOOK_LSPLT_MAX_SKIPPED];
static int g_skipped_count = 0;
static int g_batch_depth = 0;
static bool g_ready = false;
static bool g_failed = false;

static bool bit_get(const uint64_t *bits, int index) {
    return (bits[index / 64] & (uint64_t) 1 << (index % 64)) != 0;
}

static void bit_set(uint64_t *bits, int index) {
    bits[index / 64] |= (uint64_t) 1 << (index % 64);
}

static bool range_contains(const box_hook_vaddr_range_t *ranges, int count,
                           uintptr_t address, uintptr_t size) {
    if (size == 0) {
        size = 1;
    }
    if (address > UINTPTR_MAX - size) {
        return false;
    }
    const uintptr_t end = address + size;
    for (int i = 0; i < count; ++i) {
        if (ranges[i].end <= ranges[i].start) {
            continue;
        }
        if (address >= ranges[i].start && end <= ranges[i].end) {
            return true;
        }
    }
    return false;
}

static uintptr_t range_limit(const box_hook_vaddr_range_t *ranges, int count,
                             uintptr_t address) {
    uintptr_t limit = 0;
    for (int i = 0; i < count; ++i) {
        if (ranges[i].end <= ranges[i].start) {
            continue;
        }
        if (address >= ranges[i].start && address < ranges[i].end && ranges[i].end > limit) {
            limit = ranges[i].end;
        }
    }
    return limit;
}

static bool readable_contains(const box_hook_elf_layout_t *layout, uintptr_t address,
                              uintptr_t size) {
    return range_contains(layout->loads, layout->load_count, address, size) &&
           range_contains(layout->elf->ranges, layout->elf->range_count, address, size);
}

static uintptr_t readable_limit(const box_hook_elf_layout_t *layout, uintptr_t address) {
    if (!range_contains(layout->loads, layout->load_count, address, 1) ||
        !range_contains(layout->elf->ranges, layout->elf->range_count, address, 1)) {
        return 0;
    }
    const uintptr_t load_limit = range_limit(layout->loads, layout->load_count, address);
    const uintptr_t map_limit = range_limit(layout->elf->ranges, layout->elf->range_count,
                                            address);
    return load_limit < map_limit ? load_limit : map_limit;
}

static bool map_entry_is_target(dev_t dev, ino_t inode, unsigned perms, bool is_private,
                                uint64_t offset, const char *path) {
    (void) dev;
    (void) inode;
    if (!is_private || (perms & PROT_READ) == 0 || offset != 0 || path == NULL ||
        path[0] == '\0' || path[0] == '[') {
        return false;
    }
    char stripped[PATH_MAX];
    const char *clean = box_syscall_strip_deleted_suffix(path, stripped, sizeof(stripped));
    const char *slash = strrchr(clean, '/');
    if (box_config_is_self_library(slash != NULL ? slash + 1 : clean)) {
        return false;
    }
    if (!box_syscall_path_has_shared_object_suffix(clean)) {
        return false;
    }
#if !BOX_HOOK_PLT_SCOPE_ALL
    if (!box_syscall_is_app_so_path(clean)) {
        return false;
    }
#endif
    return true;
}

static bool elf_build_layout(uintptr_t start, uintptr_t header_size,
                             const box_hook_known_elf_t *elf,
                             box_hook_elf_layout_t *layout) {
    if (elf == NULL || layout == NULL || header_size < sizeof(Elf64_Ehdr)) {
        return false;
    }
    if (header_size > UINTPTR_MAX - start) {
        return false;
    }
    if (!range_contains(elf->ranges, elf->range_count, start, header_size)) {
        return false;
    }
    const Elf64_Ehdr *header = (const Elf64_Ehdr *) start;
    if (memcmp(header->e_ident, ELFMAG, SELFMAG) != 0 ||
        header->e_ident[EI_CLASS] != ELFCLASS64 ||
        header->e_ident[EI_DATA] != ELFDATA2LSB ||
        header->e_ident[EI_VERSION] != EV_CURRENT ||
        (header->e_type != ET_DYN && header->e_type != ET_EXEC) ||
        header->e_machine != EM_AARCH64 || header->e_version != EV_CURRENT) {
        return false;
    }
    if (header->e_phentsize < sizeof(Elf64_Phdr) || header->e_phnum == 0 ||
        header->e_phnum > 4096 || header->e_phoff == 0) {
        return false;
    }
    const uint64_t phdr_table_size =
            (uint64_t) header->e_phnum * (uint64_t) header->e_phentsize;
    if (header->e_phoff > header_size ||
        phdr_table_size > (uint64_t) (header_size - (uintptr_t) header->e_phoff)) {
        return false;
    }
    const uintptr_t phdr_addr = start + (uintptr_t) header->e_phoff;
    if (phdr_table_size > UINTPTR_MAX - phdr_addr ||
        (phdr_addr % _Alignof(Elf64_Phdr)) != 0 ||
        !range_contains(elf->ranges, elf->range_count, phdr_addr,
                        (uintptr_t) phdr_table_size)) {
        return false;
    }
    const uint8_t *phdr_bytes = (const uint8_t *) phdr_addr;
    uintptr_t bias = 0;
    bool have_bias = false;
    uintptr_t dynamic_vaddr = 0;
    uintptr_t dynamic_size = 0;
    bool have_dynamic = false;
    for (uint16_t i = 0; i < header->e_phnum; ++i) {
        const Elf64_Phdr *phdr =
                (const Elf64_Phdr *) (phdr_bytes + (size_t) i * header->e_phentsize);
        if (phdr->p_type == PT_LOAD) {
            if (phdr->p_filesz > phdr->p_memsz) {
                return false;
            }
            if (!have_bias && phdr->p_offset == 0 && phdr->p_memsz != 0) {
                if (phdr->p_vaddr > start) {
                    return false;
                }
                bias = start - (uintptr_t) phdr->p_vaddr;
                have_bias = true;
            }
        } else if (phdr->p_type == PT_DYNAMIC && !have_dynamic && phdr->p_memsz != 0) {
            dynamic_vaddr = (uintptr_t) phdr->p_vaddr;
            dynamic_size = (uintptr_t) phdr->p_memsz;
            have_dynamic = true;
        }
    }
    if (!have_bias || bias == 0 || !have_dynamic ||
        dynamic_size < sizeof(Elf64_Dyn)) {
        return false;
    }

    layout->elf = elf;
    layout->bias = bias;
    layout->load_count = 0;
    for (uint16_t i = 0; i < header->e_phnum; ++i) {
        const Elf64_Phdr *phdr =
                (const Elf64_Phdr *) (phdr_bytes + (size_t) i * header->e_phentsize);
        if (phdr->p_type != PT_LOAD || phdr->p_memsz == 0) {
            continue;
        }
        if (phdr->p_vaddr > UINTPTR_MAX - bias) {
            return false;
        }
        const uintptr_t seg_start = bias + (uintptr_t) phdr->p_vaddr;
        if (phdr->p_memsz > UINTPTR_MAX - seg_start) {
            return false;
        }
        if (layout->load_count >= BOX_HOOK_LSPLT_MAX_LOADS) {
            return false;
        }
        layout->loads[layout->load_count].start = seg_start;
        layout->loads[layout->load_count].end = seg_start + (uintptr_t) phdr->p_memsz;
        layout->load_count++;
    }
    if (layout->load_count == 0) {
        return false;
    }
    if (dynamic_vaddr > UINTPTR_MAX - bias) {
        return false;
    }
    const uintptr_t dynamic_addr = bias + dynamic_vaddr;
    if (dynamic_size > UINTPTR_MAX - dynamic_addr ||
        (dynamic_addr % _Alignof(Elf64_Dyn)) != 0) {
        return false;
    }
    const uintptr_t dynamic_limit = readable_limit(layout, dynamic_addr);
    if (dynamic_limit == 0) {
        return false;
    }
    uintptr_t dynamic_bytes = dynamic_limit - dynamic_addr;
    if (dynamic_size < dynamic_bytes) {
        dynamic_bytes = dynamic_size;
    }
    if (dynamic_bytes < sizeof(Elf64_Dyn)) {
        return false;
    }
    size_t dynamic_count = dynamic_bytes / sizeof(Elf64_Dyn);
    if (dynamic_count > BOX_HOOK_LSPLT_MAX_DYNAMIC) {
        dynamic_count = BOX_HOOK_LSPLT_MAX_DYNAMIC;
    }
    const Elf64_Dyn *dynamic = (const Elf64_Dyn *) dynamic_addr;
    for (size_t i = 0; i < dynamic_count; ++i) {
        const Elf64_Sxword tag = dynamic[i].d_tag;
        if (tag == DT_NULL) {
            break;
        }
        bool is_pointer = false;
        uintptr_t need = sizeof(uintptr_t);
        switch (tag) {
            case DT_STRTAB:
            case DT_SYMTAB:
            case DT_JMPREL:
            case DT_REL:
            case DT_RELA:
            case DT_HASH:
                is_pointer = true;
                break;
            case DT_GNU_HASH:
                is_pointer = true;
                need = 4 * sizeof(uint32_t);
                break;
#ifdef DT_ANDROID_REL
            case DT_ANDROID_REL:
            case DT_ANDROID_RELA:
                is_pointer = true;
                break;
#endif
            default:
                break;
        }
        if (!is_pointer) {
            continue;
        }
        const uint64_t pointer = dynamic[i].d_un.d_ptr;
        if (pointer > UINTPTR_MAX - bias) {
            return false;
        }
        const uintptr_t target = bias + (uintptr_t) pointer;
        if (!readable_contains(layout, target, need)) {
            return false;
        }
    }
    layout->dynamic_addr = dynamic_addr;
    layout->dynamic_size = dynamic_size;
    return true;
}

static bool elf_layout_is_sane(uintptr_t start, uintptr_t header_size,
                               const box_hook_known_elf_t *elf) {
    box_hook_elf_layout_t layout;
    return elf_build_layout(start, header_size, elf, &layout);
}

static bool skipped_contains_locked(dev_t dev, ino_t inode) {
    for (int i = 0; i < g_skipped_count; ++i) {
        if (g_skipped[i].dev == dev && g_skipped[i].inode == inode) {
            return true;
        }
    }
    return false;
}

static void mark_skipped_locked(dev_t dev, ino_t inode) {
    if (g_skipped_count >= BOX_HOOK_LSPLT_MAX_SKIPPED) {
        return;
    }
    g_skipped[g_skipped_count].dev = dev;
    g_skipped[g_skipped_count].inode = inode;
    g_skipped_count++;
}

static void append_range_locked(box_hook_known_elf_t *elf, uintptr_t start, uintptr_t end) {
    if (end <= start) {
        return;
    }
    for (int i = 0; i < elf->range_count;) {
        if (start <= elf->ranges[i].end && end >= elf->ranges[i].start) {
            if (elf->ranges[i].start < start) {
                start = elf->ranges[i].start;
            }
            if (elf->ranges[i].end > end) {
                end = elf->ranges[i].end;
            }
            elf->ranges[i] = elf->ranges[--elf->range_count];
            i = 0;
            continue;
        }
        ++i;
    }
    if (elf->range_count >= BOX_HOOK_LSPLT_MAX_RANGES) {
        elf->ranges_overflow = true;
        return;
    }
    elf->ranges[elf->range_count].start = start;
    elf->ranges[elf->range_count].end = end;
    elf->range_count++;
}

typedef struct box_hook_discover_ctx {
    bool stopped;
} box_hook_discover_ctx_t;

static bool discover_visit(dev_t dev, ino_t inode, uintptr_t start, uintptr_t end,
                           unsigned perms, bool is_private, uint64_t offset,
                           const char *path, void *context) {
    box_hook_discover_ctx_t *ctx = (box_hook_discover_ctx_t *) context;
    if (dev == 0 || inode == 0 || path == NULL || path[0] == '\0') {
        return true;
    }

    int index = -1;
    for (int i = 0; i < g_elf_count; ++i) {
        if (g_elves[i].dev == dev && g_elves[i].inode == inode) {
            index = i;
            break;
        }
    }
    if (index >= 0) {
        box_hook_known_elf_t *known = &g_elves[index];
        if (!known->seen) {
            known->seen = true;
            known->range_count = 0;
            known->ranges_overflow = false;
        }
        if (offset == 0 && (perms & PROT_READ) != 0) {
            const uintptr_t size = end > start ? end - start : 0;
            if (known->start != start || known->header_size != size) {
                known->start = start;
                known->header_size = size;
                memset(known->registered, 0, sizeof(known->registered));
                memset(known->pending, 0, sizeof(known->pending));
                known->range_count = 0;
                known->ranges_overflow = false;
                known->validated = false;
            }
        }
        if ((perms & PROT_READ) != 0) {
            append_range_locked(known, start, end);
        }
        return true;
    }

    if (!map_entry_is_target(dev, inode, perms, is_private, offset, path)) {
        return true;
    }
    if (skipped_contains_locked(dev, inode)) {
        return true;
    }
    if (g_elf_count >= BOX_HOOK_LSPLT_MAX_ELVES) {
        LOGW("hook lsplt: ELF table full (%d), %s will not be patched",
             BOX_HOOK_LSPLT_MAX_ELVES, path);
        if (ctx != NULL) {
            ctx->stopped = true;
        }
        return false;
    }
    box_hook_known_elf_t *known = &g_elves[g_elf_count++];
    memset(known, 0, sizeof(*known));
    known->dev = dev;
    known->inode = inode;
    known->start = start;
    known->header_size = end > start ? end - start : 0;
    known->seen = true;
    known->validated = false;
    if ((perms & PROT_READ) != 0) {
        append_range_locked(known, start, end);
    }
    return true;
}

static bool discover_elves_locked(void) {
    for (int i = 0; i < g_elf_count; ++i) {
        g_elves[i].seen = false;
    }
    box_hook_discover_ctx_t ctx;
    ctx.stopped = false;
    const bool scan_ok = box_lsplt_bridge_scan_maps(&discover_visit, &ctx);
    if (!scan_ok) {
        LOGW("hook lsplt: unable to scan process maps; retry later");
        return false;
    }
    if (!ctx.stopped) {
        for (int i = 0; i < g_elf_count;) {
            if (!g_elves[i].seen) {
                g_elves[i] = g_elves[--g_elf_count];
                continue;
            }
            ++i;
        }
    }
    for (int i = 0; i < g_elf_count;) {
        box_hook_known_elf_t *elf = &g_elves[i];
        if (!elf->validated) {
            if (elf->ranges_overflow ||
                !elf_layout_is_sane(elf->start, elf->header_size, elf)) {
                LOGW("hook lsplt: skip ELF with unusable dynamic layout (inode=%llu)",
                     (unsigned long long) elf->inode);
                mark_skipped_locked(elf->dev, elf->inode);
                g_elves[i] = g_elves[--g_elf_count];
                continue;
            }
            elf->validated = true;
        }
        ++i;
    }
    return true;
}

static uint32_t symbol_name_hash(const char *name) {
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *) name; *p != '\0'; ++p) {
        hash ^= *p;
        hash *= 16777619u;
    }
    return hash;
}

static bool gnu_hash_symbol_count(const box_hook_elf_layout_t *layout, uintptr_t addr,
                                  uint32_t *count_out) {
    const uintptr_t limit = readable_limit(layout, addr);
    if (limit == 0 || (addr & 3u) != 0 || limit - addr < 4 * sizeof(uint32_t)) {
        return false;
    }
    const uint32_t *raw = (const uint32_t *) addr;
    const uint32_t bucket_count = raw[0];
    const uint32_t symbol_offset = raw[1];
    const uint32_t bloom_size = raw[2];
    if (bucket_count == 0 || bloom_size == 0 ||
        bucket_count > BOX_HOOK_LSPLT_MAX_SYMBOLS ||
        bloom_size > BOX_HOOK_LSPLT_MAX_SYMBOLS ||
        symbol_offset > BOX_HOOK_LSPLT_MAX_SYMBOLS) {
        return false;
    }
    const uint64_t bloom_bytes = (uint64_t) bloom_size * sizeof(uint64_t);
    const uint64_t bucket_bytes = (uint64_t) bucket_count * sizeof(uint32_t);
    if (bloom_bytes > UINTPTR_MAX - 16 ||
        bucket_bytes > UINTPTR_MAX - 16 - bloom_bytes) {
        return false;
    }
    const uint64_t header_bytes = 16 + bloom_bytes + bucket_bytes;
    if (header_bytes > (uint64_t) (limit - addr) ||
        header_bytes > UINTPTR_MAX - addr) {
        return false;
    }
    const uintptr_t chain_base = addr + (uintptr_t) header_bytes;
    const uintptr_t chain_limit = readable_limit(layout, chain_base);
    if (chain_limit == 0 || chain_limit - chain_base < sizeof(uint32_t)) {
        return false;
    }
    uintptr_t chain_entries = (chain_limit - chain_base) / sizeof(uint32_t);
    if (chain_entries > BOX_HOOK_LSPLT_MAX_SYMBOLS) {
        chain_entries = BOX_HOOK_LSPLT_MAX_SYMBOLS;
    }
    const uint32_t *buckets =
            (const uint32_t *) (addr + 16 + (uintptr_t) bloom_bytes);
    const uint32_t *chains = (const uint32_t *) chain_base;
    uint64_t count = symbol_offset;
    for (uint32_t i = 0; i < bucket_count; ++i) {
        const uint32_t bucket = buckets[i];
        if (bucket < symbol_offset) {
            continue;
        }
        uint64_t index = (uint64_t) bucket - symbol_offset;
        if (index >= chain_entries) {
            return false;
        }
        uint32_t steps = 0;
        while ((chains[index] & 1u) == 0) {
            ++index;
            ++steps;
            if (index >= chain_entries || steps > BOX_HOOK_LSPLT_MAX_SYMBOLS) {
                return false;
            }
        }
        const uint64_t last = (uint64_t) bucket + steps + 1;
        if (last > BOX_HOOK_LSPLT_MAX_SYMBOLS) {
            return false;
        }
        if (last > count) {
            count = last;
        }
    }
    if (count > UINT32_MAX) {
        return false;
    }
    *count_out = (uint32_t) count;
    return true;
}

static bool sysv_hash_symbol_count(const box_hook_elf_layout_t *layout, uintptr_t addr,
                                   uint32_t *count_out) {
    const uintptr_t limit = readable_limit(layout, addr);
    if (limit == 0 || (addr & 3u) != 0 || limit - addr < 2 * sizeof(uint32_t)) {
        return false;
    }
    const uint32_t *raw = (const uint32_t *) addr;
    const uint32_t buckets = raw[0];
    const uint32_t chains = raw[1];
    if (buckets == 0 || chains == 0 || buckets > BOX_HOOK_LSPLT_MAX_SYMBOLS ||
        chains > BOX_HOOK_LSPLT_MAX_SYMBOLS) {
        return false;
    }
    const uint64_t total =
            8 + ((uint64_t) buckets + chains) * sizeof(uint32_t);
    if (total > (uint64_t) (limit - addr)) {
        return false;
    }
    *count_out = chains;
    return true;
}

static bool elf_visit_dynamic_symbols(uintptr_t start, uintptr_t header_size,
                                      const box_hook_known_elf_t *elf,
                                      box_hook_symbol_visitor_t visit, void *context) {
    if (visit == NULL) {
        return false;
    }
    box_hook_elf_layout_t layout;
    if (!elf_build_layout(start, header_size, elf, &layout)) {
        return false;
    }
    const uintptr_t dynamic_limit = readable_limit(&layout, layout.dynamic_addr);
    if (dynamic_limit == 0) {
        return false;
    }
    uintptr_t dynamic_bytes = dynamic_limit - layout.dynamic_addr;
    if (layout.dynamic_size < dynamic_bytes) {
        dynamic_bytes = layout.dynamic_size;
    }
    size_t dynamic_count = dynamic_bytes / sizeof(Elf64_Dyn);
    if (dynamic_count > BOX_HOOK_LSPLT_MAX_DYNAMIC) {
        dynamic_count = BOX_HOOK_LSPLT_MAX_DYNAMIC;
    }
    const Elf64_Dyn *dynamic = (const Elf64_Dyn *) layout.dynamic_addr;
    uintptr_t symtab_vaddr = 0;
    uintptr_t strtab_vaddr = 0;
    uintptr_t gnu_hash_vaddr = 0;
    uintptr_t hash_vaddr = 0;
    uintptr_t strtab_size = 0;
    uintptr_t syment = 0;
    for (size_t i = 0; i < dynamic_count; ++i) {
        const Elf64_Sxword tag = dynamic[i].d_tag;
        if (tag == DT_NULL) {
            break;
        }
        switch (tag) {
            case DT_SYMTAB:
                symtab_vaddr = (uintptr_t) dynamic[i].d_un.d_ptr;
                break;
            case DT_STRTAB:
                strtab_vaddr = (uintptr_t) dynamic[i].d_un.d_ptr;
                break;
            case DT_GNU_HASH:
                gnu_hash_vaddr = (uintptr_t) dynamic[i].d_un.d_ptr;
                break;
            case DT_HASH:
                hash_vaddr = (uintptr_t) dynamic[i].d_un.d_ptr;
                break;
            case DT_STRSZ:
                strtab_size = (uintptr_t) dynamic[i].d_un.d_val;
                break;
            case DT_SYMENT:
                syment = (uintptr_t) dynamic[i].d_un.d_val;
                break;
            default:
                break;
        }
    }
    if (symtab_vaddr == 0 || strtab_vaddr == 0 ||
        symtab_vaddr > UINTPTR_MAX - layout.bias ||
        strtab_vaddr > UINTPTR_MAX - layout.bias) {
        return false;
    }
    if (syment != 0 && syment != sizeof(Elf64_Sym)) {
        return false;
    }
    const uintptr_t sym_addr = layout.bias + symtab_vaddr;
    const uintptr_t str_addr = layout.bias + strtab_vaddr;
    if ((sym_addr % _Alignof(Elf64_Sym)) != 0) {
        return false;
    }
    const uintptr_t str_limit = readable_limit(&layout, str_addr);
    if (str_limit == 0 || str_limit <= str_addr) {
        return false;
    }
    uintptr_t str_bytes = str_limit - str_addr;
    if (strtab_size != 0 && strtab_size < str_bytes) {
        str_bytes = strtab_size;
    }
    if (str_bytes == 0) {
        return false;
    }
    uint32_t symbol_count = 0;
    if (gnu_hash_vaddr != 0) {
        if (gnu_hash_vaddr > UINTPTR_MAX - layout.bias) {
            return false;
        }
        if (!gnu_hash_symbol_count(&layout, layout.bias + gnu_hash_vaddr, &symbol_count)) {
            return false;
        }
    }
    if (symbol_count == 0 && hash_vaddr != 0) {
        if (hash_vaddr > UINTPTR_MAX - layout.bias) {
            return false;
        }
        if (!sysv_hash_symbol_count(&layout, layout.bias + hash_vaddr, &symbol_count)) {
            return false;
        }
    }
    if (symbol_count <= 1 ||
        (uint64_t) symbol_count > UINTPTR_MAX / sizeof(Elf64_Sym)) {
        return false;
    }
    const uintptr_t sym_bytes = (uintptr_t) symbol_count * sizeof(Elf64_Sym);
    if (!readable_contains(&layout, sym_addr, sym_bytes)) {
        return false;
    }
    const Elf64_Sym *symbols = (const Elf64_Sym *) sym_addr;
    const char *strings = (const char *) str_addr;
    for (uint32_t i = 1; i < symbol_count; ++i) {
        const Elf64_Sym *symbol = &symbols[i];
        if (symbol->st_name == 0 || symbol->st_shndx != SHN_UNDEF) {
            continue;
        }
        const uint32_t name_offset = symbol->st_name;
        if ((uintptr_t) name_offset >= str_bytes) {
            continue;
        }
        const char *name = strings + name_offset;
        if (memchr(name, '\0', str_bytes - name_offset) == NULL) {
            continue;
        }
        visit(name, context);
    }
    return true;
}

typedef struct box_hook_symbol_ctx {
    box_hook_known_elf_t *elf;
    const int *slots;
    int *pending_total;
} box_hook_symbol_ctx_t;

static void register_matching_symbol(const char *name, void *context) {
    box_hook_symbol_ctx_t *ctx = (box_hook_symbol_ctx_t *) context;
    uint32_t pos = symbol_name_hash(name) & (BOX_HOOK_SYMBOL_TABLE_SIZE - 1);
    for (int probe = 0; probe < BOX_HOOK_SYMBOL_TABLE_SIZE; ++probe) {
        const int h = ctx->slots[pos];
        if (h < 0) {
            return;
        }
        if (strcmp(g_hooks[h].symbol, name) == 0) {
            if (bit_get(ctx->elf->registered, h) || bit_get(ctx->elf->pending, h)) {
                return;
            }
            if (box_lsplt_bridge_register_hook(ctx->elf->dev, ctx->elf->inode,
                                               g_hooks[h].symbol, g_hooks[h].replacement)) {
                bit_set(ctx->elf->pending, h);
                (*ctx->pending_total)++;
            }
            return;
        }
        pos = (pos + 1) & (BOX_HOOK_SYMBOL_TABLE_SIZE - 1);
    }
}

static bool commit_locked(void) {
    if (!discover_elves_locked()) {
        return false;
    }
    if (g_hook_count == 0) {
        return true;
    }

    int slots[BOX_HOOK_SYMBOL_TABLE_SIZE];
    for (int i = 0; i < BOX_HOOK_SYMBOL_TABLE_SIZE; ++i) {
        slots[i] = -1;
    }
    for (int h = 0; h < g_hook_count; ++h) {
        uint32_t pos = symbol_name_hash(g_hooks[h].symbol) & (BOX_HOOK_SYMBOL_TABLE_SIZE - 1);
        while (slots[pos] >= 0) {
            pos = (pos + 1) & (BOX_HOOK_SYMBOL_TABLE_SIZE - 1);
        }
        slots[pos] = h;
    }

    int pending_total = 0;
    for (int e = 0; e < g_elf_count; ++e) {
        box_hook_known_elf_t *elf = &g_elves[e];
        if (!elf->seen) {
            continue;
        }
        memset(elf->pending, 0, sizeof(elf->pending));
        bool has_unregistered = false;
        for (int h = 0; h < g_hook_count; ++h) {
            if (!bit_get(elf->registered, h)) {
                has_unregistered = true;
                break;
            }
        }
        if (!has_unregistered) {
            continue;
        }
        box_hook_symbol_ctx_t ctx;
        ctx.elf = elf;
        ctx.slots = slots;
        ctx.pending_total = &pending_total;
        if (!elf_visit_dynamic_symbols(elf->start, elf->header_size, elf,
                                       &register_matching_symbol, &ctx)) {
            for (int h = 0; h < g_hook_count; ++h) {
                if (bit_get(elf->registered, h) || bit_get(elf->pending, h)) {
                    continue;
                }
                if (box_lsplt_bridge_register_hook(elf->dev, elf->inode, g_hooks[h].symbol,
                                                   g_hooks[h].replacement)) {
                    bit_set(elf->pending, h);
                    pending_total++;
                }
            }
        }
    }

    bool requested = false;
    for (int e = 0; e < g_elf_count && !requested; ++e) {
        for (int h = 0; h < g_hook_count; ++h) {
            if (bit_get(g_elves[e].pending, h)) {
                requested = true;
                break;
            }
        }
    }
    if (!requested) {
        return true;
    }

    if (!box_lsplt_bridge_commit_hook()) {
        for (int e = 0; e < g_elf_count; ++e) {
            memset(g_elves[e].pending, 0, sizeof(g_elves[e].pending));
        }
        LOGW("hook lsplt: CommitHook reported a failure; will retry on the next load");
        return false;
    }

    for (int e = 0; e < g_elf_count; ++e) {
        for (int h = 0; h < g_hook_count; ++h) {
            if (bit_get(g_elves[e].pending, h)) {
                bit_set(g_elves[e].registered, h);
            }
        }
        memset(g_elves[e].pending, 0, sizeof(g_elves[e].pending));
    }
    if (pending_total > 0) {
        LOGI("hook lsplt: committed %d new hook slots across %d known ELFs", pending_total,
             g_elf_count);
    }
    return true;
}

static int add_hook_locked(const box_hook_install_t *request) {
    if (request == NULL || request->symbol == NULL || request->replacement == NULL) {
        return -1;
    }
    const size_t length = strnlen(request->symbol, BOX_HOOK_SYMBOL_NAME_MAX + 1);
    if (length == 0 || length > BOX_HOOK_SYMBOL_NAME_MAX) {
        LOGE("hook lsplt: invalid symbol name");
        return -1;
    }
    for (int i = 0; i < g_hook_count; ++i) {
        if (strcmp(g_hooks[i].symbol, request->symbol) == 0) {
            if (g_hooks[i].replacement == (void *) request->replacement) {
                return i;
            }
            LOGE("hook lsplt: %s already registered with a different replacement",
                 request->symbol);
            return -1;
        }
    }
    if (g_hook_count >= BOX_HOOK_LSPLT_MAX_HOOKS) {
        LOGE("hook lsplt: hook table full (%d), %s not installed",
             BOX_HOOK_LSPLT_MAX_HOOKS, request->symbol);
        return -1;
    }
    memcpy(g_hooks[g_hook_count].symbol, request->symbol, length + 1);
    g_hooks[g_hook_count].replacement = (void *) request->replacement;
    return g_hook_count++;
}

static void on_library_loaded(const char *path) {
    if (path != NULL && path[0] != '\0') {
        char stripped[PATH_MAX];
        const char *clean =
                box_syscall_strip_deleted_suffix(path, stripped, sizeof(stripped));
        const char *slash = strrchr(clean, '/');
        if (box_config_is_self_library(slash != NULL ? slash + 1 : clean)) {
            return;
        }
    }
    pthread_mutex_lock(&g_mutex);
    if (!g_ready || g_hook_count == 0) {
        pthread_mutex_unlock(&g_mutex);
        return;
    }
    (void) commit_locked();
    pthread_mutex_unlock(&g_mutex);
}

static bool ensure_initialized(void) {
    pthread_mutex_lock(&g_mutex);
    if (g_ready) {
        pthread_mutex_unlock(&g_mutex);
        return true;
    }
    if (g_failed) {
        pthread_mutex_unlock(&g_mutex);
        return false;
    }
    if (!box_syscall_register_library_load_observer(&on_library_loaded)) {
        LOGE("hook lsplt: unable to register the library load observer");
        g_failed = true;
        pthread_mutex_unlock(&g_mutex);
        return false;
    }
    g_ready = true;
    pthread_mutex_unlock(&g_mutex);
    return true;
}

bool box_hook_lsplt_prepare(void) {
    return ensure_initialized();
}

bool box_hook_lsplt_install(const box_hook_install_t *request, bool *registered) {
    if (registered != NULL) {
        *registered = false;
    }
    if (request == NULL || request->symbol == NULL || request->replacement == NULL) {
        return false;
    }
    if (!ensure_initialized()) {
        return false;
    }

    bool accepted = false;
    bool publish = false;
    bool publish_conflict = false;
    void (*publish_fn)(dobby_dummy_func_t original, void *context) = NULL;
    void *publish_context = NULL;
    dobby_dummy_func_t publish_original = NULL;

    pthread_mutex_lock(&g_mutex);
    const bool batched = g_batch_depth > 0;
    if (add_hook_locked(request) < 0) {
        pthread_mutex_unlock(&g_mutex);
        return false;
    }
    accepted = batched ? true : commit_locked();
    if (accepted && request->publish != NULL && request->target != NULL) {
        if (request->target == (void *) request->replacement) {
            publish_conflict = true;
        } else {
            publish = true;
            publish_fn = request->publish;
            publish_context = request->context;
            publish_original = (dobby_dummy_func_t) request->target;
        }
    }
    pthread_mutex_unlock(&g_mutex);

    if (registered != NULL) {
        *registered = accepted;
    }
    if (publish_conflict) {
        LOGE("hook lsplt: %s: refusing to publish the replacement itself as the "
             "original implementation",
             request->symbol);
    }
    if (publish) {
        publish_fn(publish_original, publish_context);
    }
    return accepted;
}

void box_hook_lsplt_batch_begin(void) {
    pthread_mutex_lock(&g_mutex);
    g_batch_depth++;
    pthread_mutex_unlock(&g_mutex);
}

void box_hook_lsplt_batch_end(void) {
    pthread_mutex_lock(&g_mutex);
    if (g_batch_depth > 0) {
        g_batch_depth--;
    }
    if (g_batch_depth == 0 && g_ready && g_hook_count > 0) {
        (void) commit_locked();
    }
    pthread_mutex_unlock(&g_mutex);
}
