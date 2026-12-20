#include "lsplant-bridge.h"

#include <android/log.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <string_view>

#include <lsplant.hpp>

#include "common/xdl-bridge.h"

#if defined(LSPLANT_HELPER_HAS_XZ)
#include <lzma.h>
#endif

#define LOG_TAG "LSPlant"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace box {
namespace {

struct Slice {
    const char *data;
    size_t size;
};

bool SliceEquals(Slice slice, Slice other)
{
    return slice.size == other.size && memcmp(slice.data, other.data, slice.size) == 0;
}

bool SliceHasPrefix(Slice text, Slice prefix)
{
    return text.size >= prefix.size && memcmp(text.data, prefix.data, prefix.size) == 0;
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

char *DupString(const char *text, size_t size)
{
    if (text == nullptr || size == std::numeric_limits<size_t>::max()) return nullptr;
    char *copy = static_cast<char *>(malloc(size + 1));
    if (copy == nullptr) return nullptr;
    memcpy(copy, text, size);
    copy[size] = '\0';
    return copy;
}

class ElfImage {
public:
    ElfImage() = default;

    ~ElfImage()
    {
        UnmapFile();
        free(debugdata_);
        free(path_);
    }

    ElfImage(const ElfImage &) = delete;
    ElfImage &operator=(const ElfImage &) = delete;

    bool Load(const char *wanted_name)
    {
        if (!FindInLinker(wanted_name)) {
            LOGE("ElfImage: module '%s' not found", wanted_name);
            return false;
        }
        if (!MapFile()) {
            LOGE("ElfImage: failed to mmap '%s'", path_);
            return false;
        }
        if (!ParseMainELF()) {
            LOGE("ElfImage: failed to parse '%s'", path_);
            return false;
        }
        return true;
    }

    void *GetSymbol(Slice name) const
    {
        void *address = LookupDynsym(name);
        if (address != nullptr) return address;
        address = LookupSymtab(name);
        if (address != nullptr) return address;
        return LookupDebugSymtab(name);
    }

    void *GetSymbolPrefix(Slice prefix) const
    {
        void *address = LookupSymtabPrefix(prefix);
        if (address != nullptr) return address;
        address = LookupDebugSymtabPrefix(prefix);
        if (address != nullptr) return address;
        return LookupDynsymPrefix(prefix);
    }

private:
    static bool RangeValid(uint64_t offset, uint64_t size, size_t image_size)
    {
        return offset <= image_size && size <= image_size - offset;
    }

    static bool SectionNameEquals(const char *names, size_t names_size, uint32_t offset,
                                  const char *expected)
    {
        if (names == nullptr) return false;
        const size_t length = strlen(expected);
        if (offset >= names_size || length >= names_size - offset) return false;
        return memcmp(names + offset, expected, length) == 0 && names[offset + length] == '\0';
    }

    bool FindInLinker(const char *wanted_name)
    {
        void *handle = box_xdl_open(wanted_name, XDL_DEFAULT);
        if (handle == nullptr) return false;

        const char *path = nullptr;
        uintptr_t load_bias = 0;
        const void *phdr = nullptr;
        size_t phnum = 0;
        const bool info_ok =
                box_xdl_library_info(handle, &path, &load_bias, &phdr, &phnum);
        char *copy = (info_ok && path != nullptr) ? DupString(path, strlen(path)) : nullptr;
        box_xdl_close(handle);

        if (copy == nullptr || phdr == nullptr || phnum == 0 || phnum > 65535) {
            free(copy);
            return false;
        }

        const ElfW(Phdr) *headers = static_cast<const ElfW(Phdr) *>(phdr);
        const ElfW(Phdr) *first_load = nullptr;
        for (size_t i = 0; i < phnum; ++i) {
            const ElfW(Phdr) *ph = &headers[i];
            if (ph->p_type != PT_LOAD) continue;
            if (first_load == nullptr || ph->p_vaddr < first_load->p_vaddr) first_load = ph;
        }
        if (first_load == nullptr || first_load->p_vaddr < first_load->p_offset) {
            free(copy);
            return false;
        }
        const uintptr_t delta = static_cast<uintptr_t>(first_load->p_vaddr) -
                                static_cast<uintptr_t>(first_load->p_offset);
        if (delta > std::numeric_limits<uintptr_t>::max() - load_bias) {
            free(copy);
            return false;
        }
        path_ = copy;
        base_ = load_bias + delta;
        return true;
    }

    bool MapFile()
    {
        const int fd = open(path_, O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            LOGE("ElfImage: open(%s) failed: %s", path_, strerror(errno));
            return false;
        }

        struct stat st;
        if (fstat(fd, &st) != 0) {
            LOGE("ElfImage: fstat(%s) failed: %s", path_, strerror(errno));
            close(fd);
            return false;
        }
        if (st.st_size <= 0 ||
            static_cast<uint64_t>(st.st_size) > std::numeric_limits<size_t>::max()) {
            LOGE("ElfImage: invalid file size: %lld", static_cast<long long>(st.st_size));
            close(fd);
            return false;
        }

        file_size_ = static_cast<size_t>(st.st_size);
        void *mapped = mmap(nullptr, file_size_, PROT_READ, MAP_PRIVATE, fd, 0);
        close(fd);
        if (mapped == MAP_FAILED) {
            LOGE("ElfImage: mmap failed: %s", strerror(errno));
            file_size_ = 0;
            return false;
        }

        file_map_ = mapped;
        return true;
    }

    void UnmapFile()
    {
        if (file_map_ == nullptr) return;
        munmap(file_map_, file_size_);
        file_map_ = nullptr;
        file_size_ = 0;
    }

    static bool ValidateELF(const void *data, size_t size)
    {
        if (data == nullptr || size < sizeof(ElfW(Ehdr))) return false;
        const ElfW(Ehdr) *ehdr = static_cast<const ElfW(Ehdr) *>(data);
        if (memcmp(ehdr->e_ident, ELFMAG, SELFMAG) != 0) return false;
#if __LP64__
        if (ehdr->e_ident[EI_CLASS] != ELFCLASS64) return false;
#else
        if (ehdr->e_ident[EI_CLASS] != ELFCLASS32) return false;
#endif
        if (ehdr->e_ident[EI_DATA] != ELFDATA2LSB) return false;
        if (ehdr->e_ident[EI_VERSION] != EV_CURRENT) return false;
        return true;
    }

    bool ParseMainELF()
    {
        if (!ValidateELF(file_map_, file_size_)) {
            LOGE("ElfImage: invalid ELF");
            return false;
        }
        main_header_ = static_cast<const ElfW(Ehdr) *>(file_map_);
        if (!ParseHeaders(main_header_, file_map_, file_size_, false)) return false;

        FindGnuDebugData();
        if (debugdata_offset_ != 0 && debugdata_size_ != 0) {
            if (!DecompressGnuDebugData()) {
                LOGW("ElfImage: failed to decompress .gnu_debugdata");
            }
        }
        return true;
    }

    bool ParseHeaders(const ElfW(Ehdr) *header, const void *image, size_t image_size, bool debug)
    {
        if (header == nullptr || image == nullptr || image_size < sizeof(ElfW(Ehdr))) return false;
        if (header->e_shentsize != sizeof(ElfW(Shdr)) || header->e_shoff == 0 ||
            header->e_shnum == 0 || header->e_shstrndx >= header->e_shnum) {
            return false;
        }
        const uint64_t table_size =
                static_cast<uint64_t>(header->e_shnum) * sizeof(ElfW(Shdr));
        if (!RangeValid(header->e_shoff, table_size, image_size)) {
            LOGE("ElfImage: section header table out of range");
            return false;
        }

        const uintptr_t image_address = reinterpret_cast<uintptr_t>(image);
        const ElfW(Shdr) *sections =
                reinterpret_cast<const ElfW(Shdr) *>(image_address + header->e_shoff);
        const ElfW(Shdr) &shstr = sections[header->e_shstrndx];
        if (!RangeValid(shstr.sh_offset, shstr.sh_size, image_size)) return false;
        const char *section_strings =
                reinterpret_cast<const char *>(image_address + shstr.sh_offset);
        const size_t section_strings_size = static_cast<size_t>(shstr.sh_size);

        for (size_t i = 0; i < header->e_shnum; ++i) {
            const ElfW(Shdr) &sh = sections[i];
            if (!RangeValid(sh.sh_offset, sh.sh_size, image_size)) continue;
            const uintptr_t section_address = image_address + sh.sh_offset;

            switch (sh.sh_type) {
                case SHT_DYNSYM: {
                    if (debug || dynsym_ != nullptr) break;
                    if (sh.sh_entsize != sizeof(ElfW(Sym)) ||
                        sh.sh_size < sizeof(ElfW(Sym)) || sh.sh_link >= header->e_shnum) {
                        break;
                    }
                    const ElfW(Shdr) &str = sections[sh.sh_link];
                    if (!RangeValid(str.sh_offset, str.sh_size, image_size)) break;
                    const size_t count =
                            static_cast<size_t>(sh.sh_size) / sizeof(ElfW(Sym));
                    if (count == 0 || count > UINT32_MAX) break;
                    dynstr_ = reinterpret_cast<const char *>(image_address + str.sh_offset);
                    dynstr_size_ = static_cast<size_t>(str.sh_size);
                    dynsym_ = reinterpret_cast<const ElfW(Sym) *>(section_address);
                    dynsym_count_ = count;
                    break;
                }

                case SHT_SYMTAB: {
                    if (!SectionNameEquals(section_strings, section_strings_size, sh.sh_name,
                                           ".symtab")) {
                        break;
                    }
                    if (sh.sh_entsize != sizeof(ElfW(Sym)) ||
                        sh.sh_size < sizeof(ElfW(Sym)) || sh.sh_link >= header->e_shnum) {
                        break;
                    }
                    const ElfW(Shdr) &str = sections[sh.sh_link];
                    if (!RangeValid(str.sh_offset, str.sh_size, image_size)) break;
                    const char *strtab =
                            reinterpret_cast<const char *>(image_address + str.sh_offset);
                    const size_t strtab_size = static_cast<size_t>(str.sh_size);
                    const ElfW(Sym) *syms =
                            reinterpret_cast<const ElfW(Sym) *>(section_address);
                    const size_t count = static_cast<size_t>(sh.sh_size) / sizeof(ElfW(Sym));
                    if (!debug) {
                        symtab_ = syms;
                        symtab_count_ = count;
                        symtab_str_ = strtab;
                        symtab_str_size_ = strtab_size;
                    } else {
                        debug_symtab_ = syms;
                        debug_symtab_count_ = count;
                        debug_symtab_str_ = strtab;
                        debug_symtab_str_size_ = strtab_size;
                    }
                    break;
                }

                case SHT_HASH: {
                    if (debug || elf_hash_data_ != nullptr || sh.sh_size < 2 * sizeof(uint32_t)) {
                        break;
                    }
                    const auto *raw = reinterpret_cast<const uint32_t *>(section_address);
                    const uint32_t buckets = raw[0];
                    const uint32_t nchain = raw[1];
                    if (buckets == 0 || nchain == 0 || nchain > UINT32_MAX - buckets) break;
                    const uint64_t needed =
                            8 + (static_cast<uint64_t>(buckets) + nchain) * sizeof(uint32_t);
                    if (needed > sh.sh_size) break;
                    elf_hash_buckets_ = buckets;
                    elf_hash_data_ = raw + 2;
                    elf_hash_chain_count_ = nchain;
                    break;
                }

                case SHT_GNU_HASH: {
                    if (debug || gnu_hash_ || sh.sh_size < 4 * sizeof(uint32_t)) break;
                    const auto *raw = reinterpret_cast<const uint32_t *>(section_address);
                    const uint32_t buckets = raw[0];
                    const uint32_t symndx = raw[1];
                    const uint32_t bloom_size = raw[2];
                    const uint32_t bloom_shift = raw[3];
                    if (buckets == 0 || bloom_size == 0 || buckets > (1u << 20) ||
                        bloom_shift >= 32) {
                        break;
                    }
                    const uint64_t bloom_bytes =
                            static_cast<uint64_t>(bloom_size) * sizeof(ElfW(Addr));
                    const uint64_t bucket_bytes = static_cast<uint64_t>(buckets) * 4;
                    if (bloom_bytes > std::numeric_limits<size_t>::max() - 16 ||
                        bucket_bytes > std::numeric_limits<size_t>::max() - 16 - bloom_bytes) {
                        break;
                    }
                    const uint64_t header_size = 16 + bloom_bytes + bucket_bytes;
                    if (header_size > sh.sh_size) break;
                    gnu_hash_buckets_ = buckets;
                    gnu_hash_symndx_ = symndx;
                    gnu_hash_bloom_size_ = bloom_size;
                    gnu_hash_shift_ = bloom_shift;
                    gnu_hash_bloom_ =
                            reinterpret_cast<const ElfW(Addr) *>(section_address + 16);
                    gnu_hash_bucket_ = reinterpret_cast<const uint32_t *>(
                            section_address + 16 + bloom_bytes);
                    gnu_hash_chain_ = reinterpret_cast<const uint32_t *>(
                            section_address + header_size);
                    gnu_hash_chain_count_ = static_cast<uint32_t>(std::min<uint64_t>(
                            (sh.sh_size - header_size) / sizeof(uint32_t), UINT32_MAX));
                    gnu_hash_ = true;
                    break;
                }

                case SHT_PROGBITS:
                    if (debug || bias_valid_ || (sh.sh_flags & SHF_ALLOC) == 0 ||
                        sh.sh_addr == 0 || sh.sh_addr < sh.sh_offset) {
                        break;
                    }
                    bias_ = static_cast<uintptr_t>(sh.sh_addr - sh.sh_offset);
                    bias_valid_ = true;
                    break;

                default:
                    break;
            }
        }
        return true;
    }

    void FindGnuDebugData()
    {
        if (main_header_ == nullptr || file_map_ == nullptr) return;
        if (main_header_->e_shentsize != sizeof(ElfW(Shdr)) || main_header_->e_shnum == 0 ||
            main_header_->e_shstrndx >= main_header_->e_shnum) {
            return;
        }
        if (!RangeValid(main_header_->e_shoff,
                        static_cast<uint64_t>(main_header_->e_shnum) * sizeof(ElfW(Shdr)),
                        file_size_)) {
            return;
        }
        const uintptr_t file_address = reinterpret_cast<uintptr_t>(file_map_);
        const ElfW(Shdr) *sections =
                reinterpret_cast<const ElfW(Shdr) *>(file_address + main_header_->e_shoff);
        const ElfW(Shdr) &shstr = sections[main_header_->e_shstrndx];
        if (!RangeValid(shstr.sh_offset, shstr.sh_size, file_size_)) return;
        const char *names = reinterpret_cast<const char *>(file_address + shstr.sh_offset);
        const size_t names_size = static_cast<size_t>(shstr.sh_size);

        for (size_t i = 0; i < main_header_->e_shnum; ++i) {
            const ElfW(Shdr) &sh = sections[i];
            if (!RangeValid(sh.sh_offset, sh.sh_size, file_size_)) continue;
            if (!SectionNameEquals(names, names_size, sh.sh_name, ".gnu_debugdata")) continue;
            debugdata_offset_ = sh.sh_offset;
            debugdata_size_ = static_cast<size_t>(sh.sh_size);
            return;
        }
    }

    bool DecompressGnuDebugData()
    {
#if defined(LSPLANT_HELPER_HAS_XZ)
        return DecompressGnuDebugDataXZ();
#else
        LOGW("ElfImage: .gnu_debugdata exists but XZ decoder is not compiled in");
        return false;
#endif
    }

#if defined(LSPLANT_HELPER_HAS_XZ)
    bool DecompressGnuDebugDataXZ()
    {
        if (file_map_ == nullptr || debugdata_size_ == 0 || debugdata_offset_ > file_size_ ||
            debugdata_size_ > file_size_ - debugdata_offset_) {
            return false;
        }
        constexpr size_t kMaxOutput = 256u * 1024u * 1024u;
        constexpr size_t kChunk = 64u * 1024u;
        size_t capacity = debugdata_size_ > kMaxOutput / 10 ? kMaxOutput : debugdata_size_ * 10;
        if (capacity < kChunk) capacity = kChunk;
        if (capacity > kMaxOutput) capacity = kMaxOutput;
        uint8_t *out = static_cast<uint8_t *>(malloc(capacity));
        if (out == nullptr) return false;

        lzma_stream stream = LZMA_STREAM_INIT;
        if (lzma_stream_decoder(&stream, 64u * 1024u * 1024u, 0) != LZMA_OK) {
            LOGE("ElfImage: lzma_stream_decoder init failed");
            free(out);
            return false;
        }
        stream.next_in = static_cast<const uint8_t *>(file_map_) + debugdata_offset_;
        stream.avail_in = debugdata_size_;
        stream.next_out = out;
        stream.avail_out = capacity;

        size_t produced = 0;
        lzma_ret ret = LZMA_OK;
        for (size_t rounds = 0;; ++rounds) {
            if (stream.avail_out == 0) {
                if (capacity >= kMaxOutput) {
                    ret = LZMA_BUF_ERROR;
                    break;
                }
                const size_t next =
                        capacity > kMaxOutput / 2 ? kMaxOutput : capacity * 2;
                uint8_t *grown = static_cast<uint8_t *>(realloc(out, next));
                if (grown == nullptr) {
                    ret = LZMA_MEM_ERROR;
                    break;
                }
                out = grown;
                stream.next_out = out + produced;
                stream.avail_out = next - produced;
                capacity = next;
            }
            ret = lzma_code(&stream, LZMA_FINISH);
            produced = capacity - stream.avail_out;
            if (ret == LZMA_STREAM_END) break;
            if (ret != LZMA_OK || rounds > (1u << 22)) {
                if (ret == LZMA_OK) ret = LZMA_BUF_ERROR;
                break;
            }
        }
        lzma_end(&stream);

        if (ret != LZMA_STREAM_END) {
            LOGE("ElfImage: xz decompress failed, ret=%d", ret);
            free(out);
            return false;
        }
        if (!ValidateELF(out, produced)) {
            LOGE("ElfImage: decompressed data is not a valid ELF");
            free(out);
            return false;
        }

        debugdata_ = out;
        debugdata_len_ = produced;
        if (!ParseHeaders(reinterpret_cast<const ElfW(Ehdr) *>(out), out, produced, true)) {
            debugdata_ = nullptr;
            debugdata_len_ = 0;
            debug_symtab_ = nullptr;
            debug_symtab_count_ = 0;
            debug_symtab_str_ = nullptr;
            debug_symtab_str_size_ = 0;
            free(out);
            return false;
        }
        return true;
    }
#endif

    void *LookupDynsymHash(Slice name) const
    {
        if (dynsym_ == nullptr || dynstr_ == nullptr || dynsym_count_ == 0) return nullptr;

        if (gnu_hash_ && gnu_hash_bloom_ != nullptr && gnu_hash_bucket_ != nullptr &&
            gnu_hash_chain_ != nullptr && gnu_hash_buckets_ != 0 &&
            gnu_hash_bloom_size_ != 0 && gnu_hash_chain_count_ != 0) {
            uint32_t hash = 5381;
            for (size_t i = 0; i < name.size; ++i) {
                hash = hash * 33 + static_cast<unsigned char>(name.data[i]);
            }
            const size_t bits = sizeof(ElfW(Addr)) * 8;
            const ElfW(Addr) bloom = gnu_hash_bloom_[(hash / bits) % gnu_hash_bloom_size_];
            const ElfW(Addr) mask = (static_cast<ElfW(Addr)>(1) << (hash % bits)) |
                                    (static_cast<ElfW(Addr)>(1) <<
                                     ((hash >> gnu_hash_shift_) % bits));
            if ((bloom & mask) == mask) {
                uint32_t index = gnu_hash_bucket_[hash % gnu_hash_buckets_];
                size_t visited = 0;
                while (index >= gnu_hash_symndx_ && index < dynsym_count_) {
                    const uint64_t pos =
                            static_cast<uint64_t>(index) - gnu_hash_symndx_;
                    if (pos >= gnu_hash_chain_count_) break;
                    const uint32_t chain = gnu_hash_chain_[pos];
                    if (((chain ^ hash) >> 1) == 0) {
                        const ElfW(Sym) &symbol = dynsym_[index];
                        Slice symbol_name;
                        if (SymbolName(dynstr_, dynstr_size_, symbol.st_name, &symbol_name) &&
                            SliceEquals(symbol_name, name)) {
                            return SymbolAddress(symbol.st_value);
                        }
                    }
                    if ((chain & 1) != 0 || ++index >= dynsym_count_) break;
                    if (++visited > dynsym_count_) break;
                }
            }
        }

        if (elf_hash_data_ != nullptr && elf_hash_buckets_ != 0 && elf_hash_chain_count_ != 0) {
            uint32_t hash = 0;
            for (size_t i = 0; i < name.size; ++i) {
                hash = (hash << 4) + static_cast<unsigned char>(name.data[i]);
                const uint32_t high = hash & 0xf0000000;
                if (high != 0) hash ^= high >> 24;
                hash &= ~high;
            }
            uint32_t index = elf_hash_data_[hash % elf_hash_buckets_];
            size_t visited = 0;
            while (index != 0) {
                if (index >= dynsym_count_ || index >= elf_hash_chain_count_ ||
                    ++visited > elf_hash_chain_count_) {
                    break;
                }
                const ElfW(Sym) &symbol = dynsym_[index];
                Slice symbol_name;
                if (SymbolName(dynstr_, dynstr_size_, symbol.st_name, &symbol_name) &&
                    SliceEquals(symbol_name, name)) {
                    return SymbolAddress(symbol.st_value);
                }
                index = elf_hash_data_[elf_hash_buckets_ + index];
            }
        }
        return nullptr;
    }

    void *LookupDynsym(Slice name) const
    {
        if (dynsym_ == nullptr || dynstr_ == nullptr || dynsym_count_ == 0) return nullptr;

        void *address = LookupDynsymHash(name);
        if (address != nullptr) return address;

        for (size_t i = 1; i < dynsym_count_; ++i) {
            const ElfW(Sym) &symbol = dynsym_[i];
            if (symbol.st_value == 0) continue;
            Slice symbol_name;
            if (SymbolName(dynstr_, dynstr_size_, symbol.st_name, &symbol_name) &&
                SliceEquals(symbol_name, name)) {
                return SymbolAddress(symbol.st_value);
            }
        }
        return nullptr;
    }

    void *LookupDynsymPrefix(Slice prefix) const
    {
        if (dynsym_ == nullptr || dynstr_ == nullptr) return nullptr;

        for (size_t i = 1; i < dynsym_count_; ++i) {
            const ElfW(Sym) &symbol = dynsym_[i];
            if (symbol.st_value == 0) continue;
            Slice symbol_name;
            if (SymbolName(dynstr_, dynstr_size_, symbol.st_name, &symbol_name) &&
                SliceHasPrefix(symbol_name, prefix)) {
                return SymbolAddress(symbol.st_value);
            }
        }
        return nullptr;
    }

    void *LookupSymtab(Slice name) const
    {
        if (symtab_ == nullptr || symtab_str_ == nullptr) return nullptr;

        for (size_t i = 0; i < symtab_count_; ++i) {
            const ElfW(Sym) &symbol = symtab_[i];
            if (symbol.st_value == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            Slice symbol_name;
            if (SymbolName(symtab_str_, symtab_str_size_, symbol.st_name, &symbol_name) &&
                SliceEquals(symbol_name, name)) {
                return SymbolAddress(symbol.st_value);
            }
        }
        return nullptr;
    }

    void *LookupSymtabPrefix(Slice prefix) const
    {
        if (symtab_ == nullptr || symtab_str_ == nullptr) return nullptr;

        for (size_t i = 0; i < symtab_count_; ++i) {
            const ElfW(Sym) &symbol = symtab_[i];
            if (symbol.st_value == 0 || symbol.st_size == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            Slice symbol_name;
            if (!SymbolName(symtab_str_, symtab_str_size_, symbol.st_name, &symbol_name)) {
                continue;
            }
            if (SliceHasPrefix(symbol_name, prefix)) return SymbolAddress(symbol.st_value);
        }
        return nullptr;
    }

    void *LookupDebugSymtab(Slice name) const
    {
        if (debug_symtab_ == nullptr || debug_symtab_str_ == nullptr) return nullptr;

        for (size_t i = 0; i < debug_symtab_count_; ++i) {
            const ElfW(Sym) &symbol = debug_symtab_[i];
            if (symbol.st_value == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            Slice symbol_name;
            if (SymbolName(debug_symtab_str_, debug_symtab_str_size_, symbol.st_name,
                           &symbol_name) &&
                SliceEquals(symbol_name, name)) {
                return SymbolAddress(symbol.st_value);
            }
        }
        return nullptr;
    }

    void *LookupDebugSymtabPrefix(Slice prefix) const
    {
        if (debug_symtab_ == nullptr || debug_symtab_str_ == nullptr) return nullptr;

        for (size_t i = 0; i < debug_symtab_count_; ++i) {
            const ElfW(Sym) &symbol = debug_symtab_[i];
            if (symbol.st_value == 0 || symbol.st_size == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            Slice symbol_name;
            if (!SymbolName(debug_symtab_str_, debug_symtab_str_size_, symbol.st_name,
                            &symbol_name)) {
                continue;
            }
            if (SliceHasPrefix(symbol_name, prefix)) return SymbolAddress(symbol.st_value);
        }
        return nullptr;
    }

    void *SymbolAddress(ElfW(Addr) value) const
    {
        if (value == 0) return nullptr;
        if (value > std::numeric_limits<uintptr_t>::max() - base_) return nullptr;
        uintptr_t address = base_ + static_cast<uintptr_t>(value);
        if (bias_valid_) {
            if (address < bias_) return nullptr;
            address -= bias_;
        }
        return reinterpret_cast<void *>(address);
    }

    char *path_ = nullptr;
    uintptr_t base_ = 0;

    void *file_map_ = nullptr;
    size_t file_size_ = 0;

    const ElfW(Ehdr) *main_header_ = nullptr;

    const ElfW(Sym) *dynsym_ = nullptr;
    size_t dynsym_count_ = 0;
    const char *dynstr_ = nullptr;
    size_t dynstr_size_ = 0;

    const ElfW(Sym) *symtab_ = nullptr;
    size_t symtab_count_ = 0;
    const char *symtab_str_ = nullptr;
    size_t symtab_str_size_ = 0;

    const ElfW(Sym) *debug_symtab_ = nullptr;
    size_t debug_symtab_count_ = 0;
    const char *debug_symtab_str_ = nullptr;
    size_t debug_symtab_str_size_ = 0;

    uint32_t elf_hash_buckets_ = 0;
    const uint32_t *elf_hash_data_ = nullptr;
    uint32_t elf_hash_chain_count_ = 0;

    bool gnu_hash_ = false;
    uint32_t gnu_hash_buckets_ = 0;
    uint32_t gnu_hash_symndx_ = 0;
    uint32_t gnu_hash_bloom_size_ = 0;
    uint32_t gnu_hash_shift_ = 0;
    const ElfW(Addr) *gnu_hash_bloom_ = nullptr;
    const uint32_t *gnu_hash_bucket_ = nullptr;
    const uint32_t *gnu_hash_chain_ = nullptr;
    uint32_t gnu_hash_chain_count_ = 0;

    uintptr_t bias_ = 0;
    bool bias_valid_ = false;

    ElfW(Off) debugdata_offset_ = 0;
    size_t debugdata_size_ = 0;
    uint8_t *debugdata_ = nullptr;
    [[maybe_unused]] size_t debugdata_len_ = 0;
};

std::mutex g_cache_mutex;
ElfImage *g_cache_image = nullptr;
bool g_cache_attempted = false;

void EnsureCacheLoaded()
{
    std::unique_lock<std::mutex> lock(g_cache_mutex);
    if (g_cache_attempted) return;
    g_cache_attempted = true;

    ElfImage *image = new (std::nothrow) ElfImage();
    if (image == nullptr) return;
    if (!image->Load("libart.so")) {
        LOGE("symbol cache: failed to parse libart");
        delete image;
        return;
    }
    g_cache_image = image;
}

void *ResolveArtSymbol(Slice name)
{
    EnsureCacheLoaded();
    if (g_cache_image == nullptr) return nullptr;

    void *address = g_cache_image->GetSymbol(name);
    if (address == nullptr) {
        LOGW("LSPlant: unresolved ART symbol '%.*s'", static_cast<int>(name.size), name.data);
    }
    return address;
}

void *ResolveArtSymbolPrefix(Slice prefix)
{
    EnsureCacheLoaded();
    if (g_cache_image == nullptr) return nullptr;

    void *address = g_cache_image->GetSymbolPrefix(prefix);
    if (address == nullptr) {
        LOGW("LSPlant: unresolved ART symbol prefix '%.*s'", static_cast<int>(prefix.size),
             prefix.data);
    }
    return address;
}

void *ArtSymbolResolverThunk(std::string_view name)
{
    return ResolveArtSymbol({name.data(), name.size()});
}

void *ArtSymbolPrefixResolverThunk(std::string_view prefix)
{
    return ResolveArtSymbolPrefix({prefix.data(), prefix.size()});
}

void BuildInitInfo(lsplant::InitInfo *info, box_lsplant_inline_hooker_t inline_hooker,
                   box_lsplant_inline_unhooker_t inline_unhooker,
                   const char *generated_class_name, const char *generated_source_name)
{
    info->inline_hooker = inline_hooker;
    info->inline_unhooker = inline_unhooker;
    info->art_symbol_resolver = ArtSymbolResolverThunk;
    info->art_symbol_prefix_resolver = ArtSymbolPrefixResolverThunk;
    info->generated_class_name =
            generated_class_name != nullptr ? generated_class_name : "LsplantGenerated";
    info->generated_source_name =
            generated_source_name != nullptr ? generated_source_name : "LsplantGeneratedSource";
}

}  // namespace
}  // namespace box

extern "C" bool box_lsplant_init(JNIEnv *env, box_lsplant_inline_hooker_t inline_hooker,
                                 box_lsplant_inline_unhooker_t inline_unhooker,
                                 const char *generated_class_name,
                                 const char *generated_source_name)
{
    if (env == nullptr) {
        LOGE("LSPlant: Init called with null JNIEnv");
        return false;
    }
    if (inline_hooker == nullptr || inline_unhooker == nullptr) {
        LOGE("LSPlant: Init called without inline hook backend");
        return false;
    }

    try {
        lsplant::InitInfo info = {};
        box::BuildInitInfo(&info, inline_hooker, inline_unhooker, generated_class_name,
                           generated_source_name);
        const bool result = lsplant::Init(env, info);
        if (!result) LOGE("LSPlant: lsplant::Init returned failure");
        return result;
    } catch (...) {
        LOGE("LSPlant: lsplant::Init threw");
        return false;
    }
}
