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
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <elf.h>
#include <limits.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "common/xdl-bridge.h"
#include "log.h"
#include "syscall/syscall.h"

#ifndef DT_RELRSZ
#define DT_RELRSZ 35
#endif

typedef struct box_crc_libc_ctx {
    uintptr_t base;
    const Elf64_Phdr *phdr;
    size_t phnum;
    bool found;
} box_crc_libc_ctx_t;

static int find_libc_module(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_crc_libc_ctx_t *ctx = (box_crc_libc_ctx_t *)data;
    if (info == NULL || info->dlpi_name == NULL || info->dlpi_name[0] != '/') {
        return 0;
    }
    const char *slash = strrchr(info->dlpi_name, '/');
    const char *name = slash != NULL ? slash + 1 : info->dlpi_name;
    if (strcmp(name, "libc.so") != 0) {
        return 0;
    }
    ctx->base = (uintptr_t)info->dlpi_addr;
    ctx->phdr = (const Elf64_Phdr *)info->dlpi_phdr;
    ctx->phnum = (size_t)info->dlpi_phnum;
    ctx->found = true;
    return 1;
}

typedef struct box_crc_perms_ctx {
    uintptr_t address;
    int prot;
    bool found;
} box_crc_perms_ctx_t;

static bool visit_perms_entry(const box_syscall_maps_entry_t *entry, void *data) {
    box_crc_perms_ctx_t *ctx = (box_crc_perms_ctx_t *)data;
    if (ctx->address < entry->start || ctx->address >= entry->end) {
        return true;
    }
    int prot = 0;
    if (entry->perm[0] == 'r') {
        prot |= PROT_READ;
    }
    if (entry->perm[1] == 'w') {
        prot |= PROT_WRITE;
    }
    if (entry->perm[2] == 'x') {
        prot |= PROT_EXEC;
    }
    ctx->prot = prot;
    ctx->found = true;
    return false;
}

static int protection_at(uintptr_t address) {
    box_crc_perms_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.address = address;
    box_syscall_for_each_maps_entry(visit_perms_entry, &ctx);
    return ctx.found ? ctx.prot : PROT_READ;
}

void box_crc_install_dynamic_hide(void) {
    box_crc_libc_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    box_xdl_iterate(find_libc_module, &ctx, XDL_FULL_PATHNAME);
    if (!ctx.found || ctx.phdr == NULL || ctx.phnum == 0) {
        return;
    }
    uintptr_t dynamic_address = 0;
    size_t dynamic_size = 0;
    for (size_t i = 0; i < ctx.phnum; ++i) {
        const Elf64_Phdr *ph = &ctx.phdr[i];
        if (ph->p_type == PT_DYNAMIC && ph->p_memsz != 0) {
            dynamic_address = ctx.base + (uintptr_t)ph->p_vaddr;
            dynamic_size = (size_t)ph->p_memsz;
            break;
        }
    }
    if (dynamic_address == 0 || dynamic_size < sizeof(Elf64_Dyn)) {
        return;
    }

    size_t page_size = box_syscall_page_size_bytes();
    if (page_size == 0) {
        page_size = 4096;
    }
    const uintptr_t page_start = dynamic_address & ~(uintptr_t)(page_size - 1);
    const uintptr_t page_end =
            (dynamic_address + dynamic_size + page_size - 1) & ~(uintptr_t)(page_size - 1);
    const int original_prot = protection_at(dynamic_address);
    if (syscall(__NR_mprotect, page_start, page_end - page_start,
                PROT_READ | PROT_WRITE) != 0) {
        return;
    }

    Elf64_Dyn *entries = (Elf64_Dyn *)dynamic_address;
    const size_t count = dynamic_size / sizeof(Elf64_Dyn);
    size_t changed = 0;
    for (size_t i = 0; i < count; ++i) {
        Elf64_Dyn *entry = &entries[i];
        if (entry->d_tag == DT_NULL) {
            break;
        }
        if (entry->d_tag == DT_PLTRELSZ || entry->d_tag == DT_RELASZ ||
            entry->d_tag == DT_RELRSZ) {
            if (entry->d_un.d_val != 0) {
                entry->d_un.d_val = 0;
                ++changed;
            }
        }
    }
    syscall(__NR_mprotect, page_start, page_end - page_start, original_prot);
    if (changed != 0) {
        LOGI("crc: hid libc relocation metadata (%zu entries)", changed);
    }
}
