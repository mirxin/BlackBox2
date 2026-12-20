// Vendored LSPlt 2.1 (LSPosed/LSPlt, LGPL-3.0-or-later), modified:
// validate ELF ranges and symbol/relocation tables before use.
#include "elf_util.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <type_traits>

#if defined(__arm__)
#define ELF_R_GENERIC_JUMP_SLOT R_ARM_JUMP_SLOT
#define ELF_R_GENERIC_GLOB_DAT R_ARM_GLOB_DAT
#define ELF_R_GENERIC_ABS R_ARM_ABS32
#elif defined(__aarch64__)
#define ELF_R_GENERIC_JUMP_SLOT R_AARCH64_JUMP_SLOT
#define ELF_R_GENERIC_GLOB_DAT R_AARCH64_GLOB_DAT
#define ELF_R_GENERIC_ABS R_AARCH64_ABS64
#elif defined(__i386__)
#define ELF_R_GENERIC_JUMP_SLOT R_386_JMP_SLOT
#define ELF_R_GENERIC_GLOB_DAT R_386_GLOB_DAT
#define ELF_R_GENERIC_ABS R_386_32
#elif defined(__x86_64__)
#define ELF_R_GENERIC_JUMP_SLOT R_X86_64_JUMP_SLOT
#define ELF_R_GENERIC_GLOB_DAT R_X86_64_GLOB_DAT
#define ELF_R_GENERIC_ABS R_X86_64_64
#elif defined(__riscv)
#define ELF_R_GENERIC_JUMP_SLOT R_RISCV_JUMP_SLOT
#define ELF_R_GENERIC_GLOB_DAT R_RISCV_64
#define ELF_R_GENERIC_ABS R_RISCV_64
#endif

#if defined(__LP64__)
#define ELF_R_SYM(info) ELF64_R_SYM(info)
#define ELF_R_TYPE(info) ELF64_R_TYPE(info)
#else
#define ELF_R_SYM(info) ELF32_R_SYM(info)
#define ELF_R_TYPE(info) ELF32_R_TYPE(info)
#endif

namespace {
struct Slice {
    const char *data;
    size_t size;
};

bool NameEquals(Slice symbol, std::string_view name)
{
    return symbol.size == name.size() && memcmp(symbol.data, name.data(), symbol.size) == 0;
}

bool SymbolName(const char *table, size_t table_size, uint32_t offset, Slice *out)
{
    if (table == nullptr || offset >= table_size) return false;
    const char *name = table + offset;
    const size_t available = table_size - offset;
    const void *nul = memchr(name, '\0', available);
    if (nul == nullptr) return false;
    out->data = name;
    out->size = static_cast<size_t>(static_cast<const char *>(nul) - name);
    return true;
}

uint32_t GnuHashValue(std::string_view name)
{
    uint32_t hash = 5381;
    for (unsigned char c : name) hash = hash * 33 + c;
    return hash;
}

uint32_t ElfHashValue(std::string_view name)
{
    uint32_t hash = 0;
    for (unsigned char c : name) {
        hash = (hash << 4) + c;
        const uint32_t high = hash & 0xf0000000;
        if (high != 0) hash ^= high >> 24;
        hash &= ~high;
    }
    return hash;
}
}  // namespace

bool Elf::Contains(uintptr_t addr, size_t size, uint32_t flags) const
{
    if (size == 0 || addr > std::numeric_limits<uintptr_t>::max() - size) return false;
    const uintptr_t end = addr + size;
    for (const auto &seg : segments_) {
        if ((seg.flags & flags) != flags) continue;
        if (addr >= seg.start && end <= seg.end) return true;
    }
    return false;
}

size_t Elf::SegmentRemaining(uintptr_t addr, uint32_t flags) const
{
    for (const auto &seg : segments_) {
        if ((seg.flags & flags) != flags) continue;
        if (addr >= seg.start && addr < seg.end) return static_cast<size_t>(seg.end - addr);
    }
    return 0;
}

bool Elf::Resolve(ElfW(Addr) off, uintptr_t *out, uint32_t flags) const
{
    if (!bias_valid_) return false;
    if (off > std::numeric_limits<uintptr_t>::max() - bias_addr_) return false;
    const uintptr_t addr = bias_addr_ + static_cast<uintptr_t>(off);
    if (!Contains(addr, 1, flags)) return false;
    *out = addr;
    return true;
}

Elf::Elf(uintptr_t base_addr, size_t map_size) : base_addr_(base_addr)
{
    if (base_addr == 0 || map_size < sizeof(ElfW(Ehdr))) return;
    header_ = reinterpret_cast<decltype(header_)>(base_addr);

    if (memcmp(header_->e_ident, ELFMAG, SELFMAG) != 0) return;
#if defined(__LP64__)
    if (ELFCLASS64 != header_->e_ident[EI_CLASS]) return;
#else
    if (ELFCLASS32 != header_->e_ident[EI_CLASS]) return;
#endif
    if (ELFDATA2LSB != header_->e_ident[EI_DATA]) return;
    if (EV_CURRENT != header_->e_ident[EI_VERSION]) return;
    if (ET_EXEC != header_->e_type && ET_DYN != header_->e_type) return;
#if defined(__arm__)
    if (EM_ARM != header_->e_machine) return;
#elif defined(__aarch64__)
    if (EM_AARCH64 != header_->e_machine) return;
#elif defined(__i386__)
    if (EM_386 != header_->e_machine) return;
#elif defined(__x86_64__)
    if (EM_X86_64 != header_->e_machine) return;
#elif defined(__riscv)
    if (EM_RISCV != header_->e_machine) return;
#else
    return;
#endif
    if (EV_CURRENT != header_->e_version) return;

    if (header_->e_phentsize != sizeof(ElfW(Phdr)) || header_->e_phnum == 0 ||
        header_->e_phnum > 4096) {
        return;
    }
    const size_t ph_table_size = static_cast<size_t>(header_->e_phnum) * sizeof(ElfW(Phdr));
    const ElfW(Off) ph_off = header_->e_phoff;
    if (ph_off > std::numeric_limits<uintptr_t>::max() - base_addr_) return;
    if (ph_off > map_size || ph_table_size > map_size - static_cast<size_t>(ph_off)) {
        return;
    }
    program_header_ =
            reinterpret_cast<ElfW(Phdr) *>(base_addr_ + static_cast<uintptr_t>(ph_off));

    ElfW(Addr) dynamic_raw = 0;
    size_t dynamic_memsz = 0;
    for (size_t i = 0; i < header_->e_phnum; ++i) {
        const ElfW(Phdr) *ph = &program_header_[i];
        if (ph->p_type == PT_LOAD && ph->p_offset == 0 && !bias_valid_) {
            if (ph->p_vaddr > base_addr_ || ph->p_filesz > ph->p_memsz) return;
            bias_addr_ = base_addr_ - ph->p_vaddr;
            bias_valid_ = true;
        } else if (ph->p_type == PT_DYNAMIC) {
            if (dynamic_raw == 0 && ph->p_memsz != 0) {
                dynamic_raw = ph->p_vaddr;
                if (ph->p_memsz > std::numeric_limits<size_t>::max()) return;
                dynamic_memsz = static_cast<size_t>(ph->p_memsz);
            }
        }
    }
    if (!bias_valid_ || dynamic_raw == 0 || dynamic_memsz < sizeof(ElfW(Dyn))) return;

    segments_.reserve(header_->e_phnum);
    for (size_t i = 0; i < header_->e_phnum; ++i) {
        const ElfW(Phdr) *ph = &program_header_[i];
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) continue;
        if (ph->p_filesz > ph->p_memsz) return;
        if (ph->p_vaddr > std::numeric_limits<uintptr_t>::max() - bias_addr_) return;
        const uintptr_t start = bias_addr_ + static_cast<uintptr_t>(ph->p_vaddr);
        if (ph->p_memsz > std::numeric_limits<uintptr_t>::max() - start) return;
        segments_.push_back({start, start + static_cast<uintptr_t>(ph->p_memsz), ph->p_flags});
    }
    if (segments_.empty()) return;

    uintptr_t dyn_addr = 0;
    if (!Resolve(dynamic_raw, &dyn_addr, PF_R)) return;
    size_t dyn_count = dynamic_memsz / sizeof(ElfW(Dyn));
    if (dyn_count == 0) return;
    if (dyn_count > 4096) dyn_count = 4096;
    if (!Contains(dyn_addr, dyn_count * sizeof(ElfW(Dyn)), PF_R)) return;

    size_t hash_sym_count = 0;
    size_t strtab_declared = 0;
    const ElfW(Dyn) *dynamic = reinterpret_cast<const ElfW(Dyn) *>(dyn_addr);
    bool terminated = false;
    for (size_t i = 0; i < dyn_count; ++i) {
        const ElfW(Dyn) &dyn = dynamic[i];
        uintptr_t addr = 0;
        switch (dyn.d_tag) {
            case DT_NULL:
                terminated = true;
                i = dyn_count;
                break;
            case DT_STRTAB:
                if (!Resolve(dyn.d_un.d_ptr, &addr, PF_R)) return;
                dyn_str_ = reinterpret_cast<const char *>(addr);
                break;
            case DT_STRSZ:
                strtab_declared = static_cast<size_t>(dyn.d_un.d_val);
                break;
            case DT_SYMTAB:
                if (!Resolve(dyn.d_un.d_ptr, &addr, PF_R)) return;
                dyn_sym_ = reinterpret_cast<ElfW(Sym) *>(addr);
                break;
            case DT_PLTREL:
                is_use_rela_ = dyn.d_un.d_val == DT_RELA;
                break;
            case DT_JMPREL:
                if (!Resolve(dyn.d_un.d_ptr, &addr, PF_R)) return;
                rel_plt_ = addr;
                break;
            case DT_PLTRELSZ:
                rel_plt_size_ = static_cast<size_t>(dyn.d_un.d_val);
                break;
            case DT_REL:
            case DT_RELA:
                if (!Resolve(dyn.d_un.d_ptr, &addr, PF_R)) return;
                rel_dyn_ = addr;
                break;
            case DT_RELSZ:
            case DT_RELASZ:
                rel_dyn_size_ = static_cast<size_t>(dyn.d_un.d_val);
                break;
            case DT_HASH: {
                if (bucket_ != nullptr) break;
                if (!Resolve(dyn.d_un.d_ptr, &addr, PF_R)) return;
                if (!Contains(addr, 2 * sizeof(uint32_t), PF_R)) return;
                const auto *raw = reinterpret_cast<const uint32_t *>(addr);
                const uint32_t buckets = raw[0];
                const uint32_t nchain = raw[1];
                if (buckets == 0 || nchain == 0 || nchain > UINT32_MAX - buckets) return;
                const uint64_t total = 8 + (static_cast<uint64_t>(buckets) + nchain) * 4;
                if (total > std::numeric_limits<size_t>::max() ||
                    !Contains(addr, static_cast<size_t>(total), PF_R)) {
                    return;
                }
                bucket_count_ = buckets;
                bucket_ = raw + 2;
                chain_count_ = nchain;
                chain_ = bucket_ + bucket_count_;
                hash_sym_count = nchain;
                break;
            }
            case DT_GNU_HASH: {
                if (bloom_ != nullptr) break;
                if (!Resolve(dyn.d_un.d_ptr, &addr, PF_R)) return;
                if (!Contains(addr, 4 * sizeof(uint32_t), PF_R)) return;
                const auto *raw = reinterpret_cast<const uint32_t *>(addr);
                const uint32_t buckets = raw[0];
                const uint32_t symndx = raw[1];
                const uint32_t bloom_size = raw[2];
                const uint32_t bloom_shift = raw[3];
                if (buckets == 0 || bloom_size == 0 || buckets > (1u << 20) ||
                    bloom_shift >= 32) {
                    return;
                }
                const uint64_t bloom_bytes =
                        static_cast<uint64_t>(bloom_size) * sizeof(ElfW(Addr));
                const uint64_t bucket_bytes = static_cast<uint64_t>(buckets) * 4;
                if (bloom_bytes > std::numeric_limits<size_t>::max() - 16 ||
                    bucket_bytes > std::numeric_limits<size_t>::max() - 16 - bloom_bytes) {
                    return;
                }
                const uint64_t header_size = 16 + bloom_bytes + bucket_bytes;
                if (header_size > std::numeric_limits<size_t>::max() ||
                    !Contains(addr, static_cast<size_t>(header_size), PF_R)) {
                    return;
                }
                const uintptr_t chain_base = addr + static_cast<uintptr_t>(header_size);
                const size_t remaining = SegmentRemaining(chain_base, PF_R);
                if (remaining < sizeof(uint32_t)) return;
                const size_t chain_entries = remaining / sizeof(uint32_t);
                sym_offset_ = symndx;
                bloom_ = reinterpret_cast<const ElfW(Addr) *>(addr + 16);
                bloom_size_ = bloom_size;
                bloom_shift_ = bloom_shift;
                gnu_bucket_count_ = buckets;
                gnu_buckets_ = reinterpret_cast<const uint32_t *>(addr + 16 + bloom_bytes);
                gnu_chain_ = reinterpret_cast<const uint32_t *>(chain_base);
                gnu_chain_count_ = static_cast<uint32_t>(
                        std::min<size_t>(chain_entries, UINT32_MAX));
                break;
            }
            default:
                break;
        }
    }
    if (!terminated) return;

    if (dyn_str_ == nullptr || dyn_sym_ == nullptr) return;
    const uintptr_t str_addr = reinterpret_cast<uintptr_t>(dyn_str_);
    const size_t str_remaining = SegmentRemaining(str_addr, PF_R);
    if (str_remaining == 0) return;
    dyn_str_size_ = strtab_declared != 0 && strtab_declared < str_remaining ? strtab_declared
                                                                             : str_remaining;

    size_t sym_count = hash_sym_count;
    if (sym_count == 0 && bloom_ != nullptr) {
        uint64_t max_index = sym_offset_;
        for (uint32_t i = 0; i < gnu_bucket_count_; ++i) {
            uint32_t index = gnu_buckets_[i];
            if (index < sym_offset_) continue;
            for (;;) {
                const uint64_t pos = static_cast<uint64_t>(index) - sym_offset_;
                if (pos >= gnu_chain_count_) return;
                const uint64_t next = static_cast<uint64_t>(index) + 1;
                if (next > max_index) max_index = next;
                if ((gnu_chain_[pos] & 1) != 0) break;
                if (index == UINT32_MAX) return;
                ++index;
            }
        }
        if (max_index == 0 || max_index > UINT32_MAX) return;
        sym_count = static_cast<size_t>(max_index);
    }
    if (sym_count == 0 || sym_count > UINT32_MAX ||
        sym_count > std::numeric_limits<size_t>::max() / sizeof(ElfW(Sym))) {
        return;
    }
    if (!Contains(reinterpret_cast<uintptr_t>(dyn_sym_), sym_count * sizeof(ElfW(Sym)), PF_R)) {
        return;
    }
    dyn_sym_count_ = sym_count;
    valid_ = true;
}

uint32_t Elf::GnuLookup(std::string_view name) const
{
    constexpr uint32_t kBloomBits = sizeof(ElfW(Addr)) * 8;
    if (bloom_ == nullptr || gnu_buckets_ == nullptr || gnu_bucket_count_ == 0 ||
        bloom_size_ == 0 || gnu_chain_ == nullptr || gnu_chain_count_ == 0 || dyn_sym_ == nullptr ||
        dyn_str_ == nullptr || dyn_sym_count_ == 0) {
        return 0;
    }
    const uint32_t hash = GnuHashValue(name);
    const ElfW(Addr) bloom_word = bloom_[(hash / kBloomBits) % bloom_size_];
    const ElfW(Addr) mask = (static_cast<ElfW(Addr)>(1) << (hash % kBloomBits)) |
                            (static_cast<ElfW(Addr)>(1) << ((hash >> bloom_shift_) % kBloomBits));
    if ((bloom_word & mask) != mask) return 0;
    uint32_t index = gnu_buckets_[hash % gnu_bucket_count_];
    if (index < sym_offset_ || index >= dyn_sym_count_) return 0;
    for (;;) {
        const uint64_t pos = static_cast<uint64_t>(index) - sym_offset_;
        if (pos >= gnu_chain_count_) return 0;
        const uint32_t chain = gnu_chain_[pos];
        if (((chain ^ hash) >> 1) == 0) {
            const ElfW(Sym) &sym = dyn_sym_[index];
            Slice symbol_name;
            if (SymbolName(dyn_str_, dyn_str_size_, sym.st_name, &symbol_name) &&
                NameEquals(symbol_name, name)) {
                return index;
            }
        }
        if ((chain & 1) != 0) break;
        if (++index >= dyn_sym_count_) break;
    }
    return 0;
}

uint32_t Elf::ElfLookup(std::string_view name) const
{
    if (bucket_ == nullptr || bucket_count_ == 0 || chain_ == nullptr || chain_count_ == 0 ||
        dyn_sym_ == nullptr || dyn_str_ == nullptr || dyn_sym_count_ == 0) {
        return 0;
    }
    const uint32_t hash = ElfHashValue(name);
    uint32_t index = bucket_[hash % bucket_count_];
    size_t visited = 0;
    while (index != 0) {
        if (index >= dyn_sym_count_ || index >= chain_count_ || ++visited > chain_count_) break;
        const ElfW(Sym) &sym = dyn_sym_[index];
        Slice symbol_name;
        if (SymbolName(dyn_str_, dyn_str_size_, sym.st_name, &symbol_name) &&
            NameEquals(symbol_name, name)) {
            return index;
        }
        index = chain_[index];
    }
    return 0;
}

uint32_t Elf::LinearLookup(std::string_view name) const
{
    if (dyn_sym_ == nullptr || dyn_str_ == nullptr || dyn_sym_count_ == 0) return 0;
    for (size_t i = 1; i < dyn_sym_count_; ++i) {
        const ElfW(Sym) &sym = dyn_sym_[i];
        Slice symbol_name;
        if (SymbolName(dyn_str_, dyn_str_size_, sym.st_name, &symbol_name) &&
            NameEquals(symbol_name, name)) {
            return static_cast<uint32_t>(i);
        }
    }
    return 0;
}

std::vector<uintptr_t> Elf::FindPltAddr(std::string_view name) const
{
    std::vector<uintptr_t> res;
    if (!valid_) return res;

    uint32_t idx = GnuLookup(name);
    if (idx == 0) idx = ElfLookup(name);
    if (idx == 0) idx = LinearLookup(name);
    if (idx == 0) return res;

    auto collect = [&]<typename T>(uintptr_t begin, size_t size, bool is_plt) {
        if (begin == 0 || size == 0 || size % sizeof(T) != 0) return;
        if (!Contains(begin, size, PF_R)) return;
        const T *rels = reinterpret_cast<const T *>(begin);
        const size_t count = size / sizeof(T);
        for (size_t i = 0; i < count; ++i) {
            const auto r_info = rels[i].r_info;
            const uint32_t r_sym = static_cast<uint32_t>(ELF_R_SYM(r_info));
            if (r_sym == 0 || r_sym != idx) continue;
            const uint32_t r_type = static_cast<uint32_t>(ELF_R_TYPE(r_info));
            if (is_plt) {
                if (r_type != ELF_R_GENERIC_JUMP_SLOT) continue;
            } else if (r_type != ELF_R_GENERIC_ABS && r_type != ELF_R_GENERIC_GLOB_DAT) {
                continue;
            }
            if (!bias_valid_) continue;
            if (rels[i].r_offset > std::numeric_limits<uintptr_t>::max() - bias_addr_) continue;
            const uintptr_t addr = bias_addr_ + static_cast<uintptr_t>(rels[i].r_offset);
            if (addr <= base_addr_) continue;
            if (!Contains(addr, sizeof(uintptr_t), PF_R)) continue;
            if (std::find(res.begin(), res.end(), addr) == res.end()) res.push_back(addr);
            if (is_plt) break;
        }
    };

    if (is_use_rela_) {
        collect.template operator()<ElfW(Rela)>(rel_plt_, rel_plt_size_, true);
        collect.template operator()<ElfW(Rela)>(rel_dyn_, rel_dyn_size_, false);
    } else {
        collect.template operator()<ElfW(Rel)>(rel_plt_, rel_plt_size_, true);
        collect.template operator()<ElfW(Rel)>(rel_dyn_, rel_dyn_size_, false);
    }
    return res;
}
