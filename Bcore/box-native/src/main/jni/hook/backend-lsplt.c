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

typedef struct box_hook_pending_hook {
    const char *symbol;
    void *replacement;
} box_hook_pending_hook_t;

#define BOX_HOOK_LSPLT_MAX_HOOKS 256
#define BOX_HOOK_LSPLT_MAX_ELVES 512
#define BOX_HOOK_LSPLT_MAX_SKIPPED 128
#define BOX_HOOK_LSPLT_MAX_LOADS 32
#define LSPLT_BITMAP_WORDS ((BOX_HOOK_LSPLT_MAX_HOOKS + 63) / 64)

typedef struct box_hook_known_elf {
    dev_t dev;
    ino_t inode;
    uintptr_t start;
    uintptr_t header_size;
    uint64_t registered[LSPLT_BITMAP_WORDS];
    uint64_t pending[LSPLT_BITMAP_WORDS];
} box_hook_known_elf_t;

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static box_hook_pending_hook_t g_hooks[BOX_HOOK_LSPLT_MAX_HOOKS];
static int g_hook_count = 0;
static box_hook_known_elf_t g_elves[BOX_HOOK_LSPLT_MAX_ELVES];
static int g_elf_count = 0;
typedef struct box_hook_skipped_elf {
    dev_t dev;
    ino_t inode;
} box_hook_skipped_elf_t;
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

typedef struct box_hook_elf_load {
    uintptr_t start;
    uintptr_t end;
} box_hook_elf_load_t;

static bool load_contains(const box_hook_elf_load_t *loads, int count, uintptr_t vaddr,
                          uintptr_t size) {
    if (size == 0) {
        size = 1;
    }
    if (vaddr > UINTPTR_MAX - size) {
        return false;
    }
    const uintptr_t end = vaddr + size;
    for (int i = 0; i < count; ++i) {
        if (vaddr >= loads[i].start && end <= loads[i].end) {
            return true;
        }
    }
    return false;
}

static bool elf_layout_is_sane(uintptr_t start, uintptr_t end) {
    if (end <= start || end - start < sizeof(Elf64_Ehdr)) {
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
        header->e_phoff == 0) {
        return false;
    }
    const uint64_t mapped_size = end - start;
    if (header->e_phoff > mapped_size ||
        (uint64_t) header->e_phnum * header->e_phentsize >
                mapped_size - header->e_phoff) {
        return false;
    }
    const uint8_t *phdr_bytes = (const uint8_t *) (start + header->e_phoff);
    uintptr_t bias = 0;
    bool have_bias = false;
    uintptr_t dynamic_vaddr = 0;
    uintptr_t dynamic_size = 0;
    bool have_dynamic = false;
    box_hook_elf_load_t loads[BOX_HOOK_LSPLT_MAX_LOADS];
    int load_count = 0;
    for (uint16_t i = 0; i < header->e_phnum; ++i) {
        const Elf64_Phdr *phdr =
                (const Elf64_Phdr *) (phdr_bytes + (size_t) i * header->e_phentsize);
        if (phdr->p_type == PT_LOAD) {
            if (phdr->p_vaddr > UINTPTR_MAX - phdr->p_memsz) {
                return false;
            }
            if (load_count < BOX_HOOK_LSPLT_MAX_LOADS) {
                loads[load_count].start = (uintptr_t) phdr->p_vaddr;
                loads[load_count].end = (uintptr_t) (phdr->p_vaddr + phdr->p_memsz);
                load_count++;
            }
            if (phdr->p_offset == 0 && start >= phdr->p_vaddr) {
                bias = start - (uintptr_t) phdr->p_vaddr;
                have_bias = true;
            }
        } else if (phdr->p_type == PT_DYNAMIC) {
            dynamic_vaddr = (uintptr_t) phdr->p_vaddr;
            dynamic_size = (uintptr_t) phdr->p_memsz;
            have_dynamic = true;
        }
    }
    if (!have_bias || !have_dynamic || bias == 0 ||
        dynamic_vaddr > UINTPTR_MAX - bias ||
        dynamic_size < sizeof(Elf64_Dyn) ||
        !load_contains(loads, load_count, dynamic_vaddr, dynamic_size)) {
        return false;
    }
    const uintptr_t dynamic_addr = bias + dynamic_vaddr;
    if (dynamic_addr <= start || dynamic_size > UINTPTR_MAX - dynamic_addr) {
        return false;
    }

    const Elf64_Dyn *dynamic = (const Elf64_Dyn *) dynamic_addr;
    const size_t dynamic_count = dynamic_size / sizeof(Elf64_Dyn);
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
        if (target <= start ||
            !load_contains(loads, load_count, (uintptr_t) pointer, need)) {
            return false;
        }
    }
    return true;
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

typedef struct box_hook_discover_ctx {
    const char *overflow_path;
} box_hook_discover_ctx_t;

static bool discover_visit(dev_t dev, ino_t inode, uintptr_t start, uintptr_t end,
                           unsigned perms, bool is_private, uint64_t offset,
                           const char *path, void *context) {
    box_hook_discover_ctx_t *ctx = (box_hook_discover_ctx_t *) context;
    if (!map_entry_is_target(dev, inode, perms, is_private, offset, path) || dev == 0 ||
        inode == 0) {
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
        if (known->start != start) {
            known->start = start;
            memset(known->registered, 0, sizeof(known->registered));
            memset(known->pending, 0, sizeof(known->pending));
        }
        return true;
    }
    if (skipped_contains_locked(dev, inode)) {
        return true;
    }
    if (g_elf_count >= BOX_HOOK_LSPLT_MAX_ELVES) {
        if (ctx->overflow_path == NULL) {
            ctx->overflow_path = path;
        }
        return false;
    }
    if (!elf_layout_is_sane(start, end)) {
        mark_skipped_locked(dev, inode);
        LOGW("hook lsplt: skip ELF with unusable dynamic layout: %s", path);
        return true;
    }
    box_hook_known_elf_t *elf = &g_elves[g_elf_count++];
    elf->dev = dev;
    elf->inode = inode;
    elf->start = start;
    elf->header_size = end - start;
    return true;
}

static void discover_elves_locked(void) {
    box_hook_discover_ctx_t ctx;
    ctx.overflow_path = NULL;
    (void) box_lsplt_bridge_scan_maps(&discover_visit, &ctx);
    if (ctx.overflow_path != NULL) {
        LOGW("hook lsplt: ELF table full (%d), %s will not be patched", BOX_HOOK_LSPLT_MAX_ELVES,
             ctx.overflow_path);
    }
}

#define BOX_HOOK_SYMBOL_TABLE_SIZE 512

typedef void (*box_hook_symbol_visitor_t)(const char *name, void *context);

static uint32_t symbol_name_hash(const char *name) {
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *) name; *p != '\0'; ++p) {
        hash ^= *p;
        hash *= 16777619u;
    }
    return hash;
}

static bool elf_dynamic_info(uintptr_t start, uintptr_t header_size, uintptr_t *bias_out,
                             uintptr_t *dynamic_addr_out, uintptr_t *dynamic_size_out) {
    if (header_size < sizeof(Elf64_Ehdr)) {
        return false;
    }
    const Elf64_Ehdr *header = (const Elf64_Ehdr *) start;
    if (memcmp(header->e_ident, ELFMAG, SELFMAG) != 0 ||
        header->e_ident[EI_CLASS] != ELFCLASS64 ||
        header->e_ident[EI_DATA] != ELFDATA2LSB ||
        header->e_phentsize < sizeof(Elf64_Phdr) || header->e_phnum == 0 ||
        header->e_phoff == 0 || header->e_phoff > header_size ||
        (uint64_t) header->e_phnum * header->e_phentsize >
                header_size - header->e_phoff) {
        return false;
    }
    const uint8_t *phdr_bytes = (const uint8_t *) (start + header->e_phoff);
    uintptr_t bias = 0;
    bool have_bias = false;
    uintptr_t dynamic_vaddr = 0;
    uintptr_t dynamic_size = 0;
    bool have_dynamic = false;
    for (uint16_t i = 0; i < header->e_phnum; ++i) {
        const Elf64_Phdr *phdr =
                (const Elf64_Phdr *) (phdr_bytes + (size_t) i * header->e_phentsize);
        if (phdr->p_type == PT_LOAD && phdr->p_offset == 0 && start >= phdr->p_vaddr) {
            bias = start - (uintptr_t) phdr->p_vaddr;
            have_bias = true;
        } else if (phdr->p_type == PT_DYNAMIC) {
            dynamic_vaddr = (uintptr_t) phdr->p_vaddr;
            dynamic_size = (uintptr_t) phdr->p_memsz;
            have_dynamic = true;
        }
    }
    if (!have_bias || !have_dynamic || bias == 0 || dynamic_vaddr > UINTPTR_MAX - bias ||
        dynamic_size < sizeof(Elf64_Dyn) ||
        dynamic_size > UINTPTR_MAX - (bias + dynamic_vaddr)) {
        return false;
    }
    *bias_out = bias;
    *dynamic_addr_out = bias + dynamic_vaddr;
    *dynamic_size_out = dynamic_size;
    return true;
}

static uint32_t gnu_hash_symbol_count(const uint32_t *header) {
    const uint32_t bucket_count = header[0];
    const uint32_t symbol_offset = header[1];
    const uint32_t bloom_size = header[2];
    if (bucket_count == 0 || bloom_size == 0) {
        return 0;
    }
    const uint64_t *bloom = (const uint64_t *) (header + 4);
    const uint32_t *buckets = (const uint32_t *) (bloom + bloom_size);
    const uint32_t *chains = buckets + bucket_count;
    uint32_t count = symbol_offset;
    for (uint32_t i = 0; i < bucket_count; ++i) {
        const uint32_t bucket = buckets[i];
        if (bucket < symbol_offset) {
            continue;
        }
        uint32_t chain = bucket - symbol_offset;
        uint32_t steps = 0;
        while ((chains[chain] & 1u) == 0) {
            if (++chain > (1u << 20) || ++steps > (1u << 20)) {
                return 0;
            }
        }
        const uint32_t last = symbol_offset + chain + 1;
        if (last > count) {
            count = last;
        }
    }
    return count > (1u << 20) ? 0 : count;
}

static bool elf_visit_dynamic_symbols(uintptr_t start, uintptr_t header_size,
                                      box_hook_symbol_visitor_t visit, void *context) {
    uintptr_t bias = 0;
    uintptr_t dynamic_addr = 0;
    uintptr_t dynamic_size = 0;
    if (!elf_dynamic_info(start, header_size, &bias, &dynamic_addr, &dynamic_size)) {
        return false;
    }
    const Elf64_Dyn *dynamic = (const Elf64_Dyn *) dynamic_addr;
    const size_t dynamic_count = dynamic_size / sizeof(Elf64_Dyn);
    uintptr_t symtab_vaddr = 0;
    uintptr_t strtab_vaddr = 0;
    uintptr_t gnu_hash_vaddr = 0;
    uintptr_t hash_vaddr = 0;
    for (size_t i = 0; i < dynamic_count; ++i) {
        const Elf64_Sxword tag = dynamic[i].d_tag;
        if (tag == DT_NULL) {
            break;
        }
        const uint64_t value = dynamic[i].d_un.d_ptr;
        switch (tag) {
            case DT_SYMTAB:
                symtab_vaddr = (uintptr_t) value;
                break;
            case DT_STRTAB:
                strtab_vaddr = (uintptr_t) value;
                break;
            case DT_GNU_HASH:
                gnu_hash_vaddr = (uintptr_t) value;
                break;
            case DT_HASH:
                hash_vaddr = (uintptr_t) value;
                break;
            default:
                break;
        }
    }
    if (symtab_vaddr == 0 || strtab_vaddr == 0 ||
        symtab_vaddr > UINTPTR_MAX - bias || strtab_vaddr > UINTPTR_MAX - bias) {
        return false;
    }
    uint32_t symbol_count = 0;
    if (gnu_hash_vaddr != 0 && gnu_hash_vaddr <= UINTPTR_MAX - bias) {
        symbol_count = gnu_hash_symbol_count((const uint32_t *) (bias + gnu_hash_vaddr));
    }
    if (symbol_count == 0 && hash_vaddr != 0 && hash_vaddr <= UINTPTR_MAX - bias) {
        symbol_count = ((const uint32_t *) (bias + hash_vaddr))[1];
    }
    if (symbol_count <= 1) {
        return false;
    }
    const Elf64_Sym *symbols = (const Elf64_Sym *) (bias + symtab_vaddr);
    const char *strings = (const char *) (bias + strtab_vaddr);
    for (uint32_t i = 1; i < symbol_count; ++i) {
        const uint32_t name_offset = symbols[i].st_name;
        visit(strings + name_offset, context);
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
    discover_elves_locked();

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
        if (!elf_visit_dynamic_symbols(elf->start, elf->header_size,
                                       &register_matching_symbol, &ctx)) {

            for (int h = 0; h < g_hook_count; ++h) {
                if (bit_get(elf->registered, h)) {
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
    for (int i = 0; i < g_hook_count; ++i) {
        if (g_hooks[i].replacement == (void *) request->replacement &&
            strcmp(g_hooks[i].symbol, request->symbol) == 0) {
            return i;
        }
    }
    if (g_hook_count >= BOX_HOOK_LSPLT_MAX_HOOKS) {
        LOGE("hook lsplt: hook table full (%d), %s not installed", BOX_HOOK_LSPLT_MAX_HOOKS,
             request->symbol);
        return -1;
    }
    g_hooks[g_hook_count].symbol = request->symbol;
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
    if (!ensure_initialized()) {
        return false;
    }

    pthread_mutex_lock(&g_mutex);
    if (add_hook_locked(request) < 0) {
        pthread_mutex_unlock(&g_mutex);
        return false;
    }
    if (registered != NULL) {
        *registered = true;
    }
    if (g_batch_depth == 0) {
        (void) commit_locked();
    }

    if (request->publish != NULL && request->target != NULL) {
        if (request->target == (void *) request->replacement) {
            LOGE("hook lsplt: %s: refusing to publish the replacement itself as the "
                 "original implementation",
                 request->symbol);
        } else {
            request->publish((dobby_dummy_func_t) request->target, request->context);
        }
    }
    pthread_mutex_unlock(&g_mutex);
    return true;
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
