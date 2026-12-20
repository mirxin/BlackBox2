#pragma once
#include <link.h>
#include <stdint.h>
#include <cstddef>
#include <string_view>
#include <vector>

class Elf {
    struct Segment {
        uintptr_t start;
        uintptr_t end;
        uint32_t flags;
    };

    ElfW(Addr) base_addr_ = 0;
    ElfW(Addr) bias_addr_ = 0;
    bool bias_valid_ = false;

    ElfW(Ehdr) *header_ = nullptr;
    ElfW(Phdr) *program_header_ = nullptr;

    ElfW(Dyn) *dynamic_ = nullptr;
    size_t dynamic_size_ = 0;

    const char *dyn_str_ = nullptr;
    size_t dyn_str_size_ = 0;
    ElfW(Sym) *dyn_sym_ = nullptr;
    size_t dyn_sym_count_ = 0;

    ElfW(Addr) rel_plt_ = 0;
    size_t rel_plt_size_ = 0;

    ElfW(Addr) rel_dyn_ = 0;
    size_t rel_dyn_size_ = 0;

    const uint32_t *bucket_ = nullptr;
    uint32_t bucket_count_ = 0;
    const uint32_t *chain_ = nullptr;
    uint32_t chain_count_ = 0;

    uint32_t sym_offset_ = 0;
    const ElfW(Addr) *bloom_ = nullptr;
    uint32_t bloom_size_ = 0;
    uint32_t bloom_shift_ = 0;
    const uint32_t *gnu_buckets_ = nullptr;
    uint32_t gnu_bucket_count_ = 0;
    const uint32_t *gnu_chain_ = nullptr;
    uint32_t gnu_chain_count_ = 0;

    bool is_use_rela_ = false;
    bool valid_ = false;

    std::vector<Segment> segments_;

    bool Contains(uintptr_t addr, size_t size, uint32_t flags) const;
    bool Resolve(ElfW(Addr) off, uintptr_t *out, uint32_t flags) const;
    size_t SegmentRemaining(uintptr_t addr, uint32_t flags) const;

    uint32_t GnuLookup(std::string_view name) const;
    uint32_t ElfLookup(std::string_view name) const;
    uint32_t LinearLookup(std::string_view name) const;

public:
    std::vector<uintptr_t> FindPltAddr(std::string_view name) const;
    Elf(uintptr_t base_addr, size_t map_size = 0);
    bool Valid() const { return valid_; }
};
