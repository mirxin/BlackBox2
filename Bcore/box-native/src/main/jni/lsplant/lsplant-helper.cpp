#include "lsplant-helper.h"

#include <android/log.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>
#if defined(LSPLANT_HELPER_HAS_XZ)
#include <lzma.h>
#endif

namespace lsplant_helper {

namespace {

// ============================================================
// Logging
// ============================================================
static constexpr const char *kTag = "LSPlant";

// #define LSPLANT_HELPER_DEBUG // uncomment to enable log print

#if defined(LSPLANT_HELPER_DEBUG)

#define LOGI(fmt, ...) \
    __android_log_print(ANDROID_LOG_INFO, kTag, fmt, ##__VA_ARGS__)

#define LOGD(fmt, ...) \
    __android_log_print(ANDROID_LOG_DEBUG, kTag, fmt, ##__VA_ARGS__)

#define LOGW(fmt, ...) \
    __android_log_print(ANDROID_LOG_WARN, kTag, fmt, ##__VA_ARGS__)

#define LOGE(fmt, ...) \
    __android_log_print(ANDROID_LOG_ERROR, kTag, fmt, ##__VA_ARGS__)
#else

#define LOGI(fmt, ...) ((void)0)
#define LOGD(fmt, ...) ((void)0)
#define LOGW(fmt, ...) ((void)0)
#define LOGE(fmt, ...) ((void)0)

#endif  // LSPLANT_HELPER_DEBUG


// ============================================================
// Utility
// ============================================================

static std::string Basename(std::string_view path)
{
    const size_t pos = path.find_last_of('/');
    if (pos == std::string_view::npos)
        return std::string(path);

    return std::string(path.substr(pos + 1));
}

template <typename T>
static T PtrOffset(void *base, ptrdiff_t offset)
{
    return reinterpret_cast<T>(
        reinterpret_cast<uintptr_t>(base) +
        static_cast<uintptr_t>(offset)
    );
}

template <typename T>
static T PtrOffsetConst(const void *base, ptrdiff_t offset)
{
    return reinterpret_cast<T>(
        reinterpret_cast<uintptr_t>(base) +
        static_cast<uintptr_t>(offset)
    );
}

// ============================================================
// ELF Image
// ============================================================

class ElfImage {
public:
    explicit ElfImage(std::string_view wanted_name)
        : wanted_name_(wanted_name)
    {
        LOGD("ElfImage: searching for '%.*s'",
             static_cast<int>(wanted_name_.size()),
             wanted_name_.data());

        if (!FindInLinker()) {
            LOGE("ElfImage: module '%.*s' not found",
                 static_cast<int>(wanted_name_.size()),
                 wanted_name_.data());
            return;
        }

        if (!MapFile()) {
            LOGE("ElfImage: failed to mmap '%s'",
                 path_.c_str());
            return;
        }

        if (!ParseMainELF()) {
            LOGE("ElfImage: failed to parse '%s'",
                 path_.c_str());
            return;
        }

        valid_ = true;

        LOGI("ElfImage: parsed %zu symbols from %s",
             symbol_count_,
             path_.c_str());
    }

    ~ElfImage()
    {
        UnmapFile();
    }

    bool IsValid() const
    {
        return valid_;
    }

    // --------------------------------------------------------
    // Exact symbol
    // --------------------------------------------------------

    void *GetSymbol(std::string_view name) const
    {
        // First: dynamic symbol table
        if (void *addr = LookupDynsym(name)) {
            return addr;
        }

        // Second: normal symbol table
        if (void *addr = LookupSymtab(name)) {
            return addr;
        }

        // Third: debugdata symbol table
        if (void *addr = LookupDebugSymtab(name)) {
            return addr;
        }

        return nullptr;
    }

    // --------------------------------------------------------
    // Prefix symbol
    // --------------------------------------------------------

    void *GetSymbolPrefix(std::string_view prefix) const
    {
        if (void *addr = LookupSymtabPrefix(prefix)) {
            return addr;
        }

        if (void *addr = LookupDebugSymtabPrefix(prefix)) {
            return addr;
        }

        // dynsym fallback
        if (void *addr = LookupDynsymPrefix(prefix)) {
            return addr;
        }

        return nullptr;
    }

    size_t SymbolCount() const
    {
        return symbol_count_;
    }

    void DumpSymbolStats() const
    {
        LOGI(
            "ElfImage: symbol stats "
            "dynsym=%zu symtab=%zu debug_symtab=%zu",
            dynsym_count_,
            symtab_count_,
            debug_symtab_count_
        );
    }

private:
    // ========================================================
    // Module discovery
    // ========================================================

    struct LinkerInfo {
        std::string_view wanted;   // 新增：要查找的模块名
        std::string path;
        uintptr_t base = 0;
        bool found = false;
    };

    static int LinkerCallback(
        struct dl_phdr_info *info,
        size_t,
        void *data
    )
    {
        auto *query = static_cast<LinkerInfo *>(data);

        if (!info)
            return 0;

        if (!info->dlpi_name || info->dlpi_name[0] == '\0') {
            return 0;
        }

        std::string_view path(info->dlpi_name);

        if (path.find(query->wanted) == std::string_view::npos) {
            return 0;
        }

        const ElfW(Phdr) *first_load = nullptr;

        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const ElfW(Phdr) *ph = &info->dlpi_phdr[i];

            if (ph->p_type != PT_LOAD)
                continue;

            if (!first_load || ph->p_vaddr < first_load->p_vaddr) {
                first_load = ph;
            }
        }

        if (!first_load)
            return 0;

        /*
         * Important:
         *
         * dlpi_addr is normally the ELF load bias.
         *
         * However, the first PT_LOAD does not necessarily
         * have p_vaddr == p_offset.
         *
         * Therefore:
         *
         * base = dlpi_addr + p_vaddr - p_offset
         */

        uintptr_t base =
            static_cast<uintptr_t>(info->dlpi_addr) +
            static_cast<uintptr_t>(first_load->p_vaddr) -
            static_cast<uintptr_t>(first_load->p_offset);

        query->path = path;
        query->base = base;
        query->found = true;

        const std::string base_name = Basename(path);

        if (base_name == query->wanted)
            return 1;

        return 0;
    }

    bool FindInLinker()
    {
        LinkerInfo info;

        info.wanted = wanted_name_;

        dl_iterate_phdr(&LinkerCallback, &info);

        if (!info.found)
            return false;

        path_ = std::move(info.path);
        base_ = reinterpret_cast<uintptr_t>(info.base);

        LOGD(
            "ElfImage: linker reports %s at %p",
            path_.c_str(),
            reinterpret_cast<void *>(base_)
        );

        return true;
    }

    // ========================================================
    // mmap
    // ========================================================

    bool MapFile()
    {
        int fd = open(path_.c_str(), O_RDONLY | O_CLOEXEC);

        if (fd < 0) {
            LOGE(
                "ElfImage: open(%s) failed: %s",
                path_.c_str(),
                strerror(errno)
            );
            return false;
        }

        struct stat st {};

        if (fstat(fd, &st) != 0) {
            LOGE(
                "ElfImage: fstat(%s) failed: %s",
                path_.c_str(),
                strerror(errno)
            );
            close(fd);
            return false;
        }

        if (st.st_size <= 0) {
            LOGE(
                "ElfImage: invalid file size: %lld",
                static_cast<long long>(st.st_size)
            );
            close(fd);
            return false;
        }

        file_size_ = static_cast<size_t>(st.st_size);

        void *mapped = mmap(
            nullptr,
            file_size_,
            PROT_READ,
            MAP_PRIVATE,
            fd,
            0
        );

        close(fd);

        if (mapped == MAP_FAILED) {
            LOGE(
                "ElfImage: mmap failed: %s",
                strerror(errno)
            );
            file_map_ = nullptr;
            file_size_ = 0;
            return false;
        }

        file_map_ = mapped;

        return true;
    }

    void UnmapFile()
    {
        if (file_map_) {
            munmap(file_map_, file_size_);
            file_map_ = nullptr;
            file_size_ = 0;
        }
    }

    // ========================================================
    // ELF validation
    // ========================================================

    bool ValidateELF(
        const void *data,
        size_t size
    ) const
    {
        if (!data || size < sizeof(ElfW(Ehdr))) {
            return false;
        }

        const auto *ehdr = static_cast<const ElfW(Ehdr) *>(data);

        if (memcmp(ehdr->e_ident, ELFMAG, SELFMAG) != 0) {
            return false;
        }

#if __LP64__
        if (ehdr->e_ident[EI_CLASS] != ELFCLASS64)
            return false;
#else
        if (ehdr->e_ident[EI_CLASS] != ELFCLASS32)
            return false;
#endif

        if (ehdr->e_ident[EI_DATA] != ELFDATA2LSB)
            return false;

        return true;
    }

    // ========================================================
    // Main ELF parser
    // ========================================================

    bool ParseMainELF()
    {
        if (!ValidateELF(file_map_, file_size_)) {
            LOGE("ElfImage: invalid ELF");
            return false;
        }

        main_header_ = static_cast<const ElfW(Ehdr) *>(file_map_);

        if (!ParseHeaders(main_header_, file_map_, file_size_, false)) {
            return false;
        }

        /*
         * .gnu_debugdata is a compressed ELF containing
         * the stripped symbol table.
         *
         * We detect it here.
         */

        FindGnuDebugData();

        /*
         * We deliberately do NOT silently pretend that
         * a fuzzy candidate is the requested symbol.
         */

        if (debugdata_offset_ && debugdata_size_) {
            LOGI(
                "ElfImage: .gnu_debugdata found "
                "offset=0x%llx size=%zu",
                static_cast<unsigned long long>(debugdata_offset_),
                debugdata_size_
            );

            /*
             * Decompression is intentionally separated.
             *
             * Android's kernel xz decoder is not part of
             * the normal NDK ABI, so this function is a
             * safe hook point for the Vector xz implementation.
             */

            if (!DecompressGnuDebugData()) {
                LOGW(
                    "ElfImage: failed to decompress "
                    ".gnu_debugdata"
                );
            } else {
                LOGI(
                    "ElfImage: .gnu_debugdata parsed"
                );
            }
        }

        return true;
    }

    // ========================================================
    // Parse section headers
    // ========================================================

    bool ParseHeaders(
        const ElfW(Ehdr) *header,
        const void *image,
        size_t image_size,
        bool debug
    )
    {
        if (!header || !image)
            return false;

        if (header->e_shoff == 0 || header->e_shnum == 0) {
            return false;
        }

        const size_t sh_table_size =
            static_cast<size_t>(header->e_shnum) *
            static_cast<size_t>(header->e_shentsize);

        if (static_cast<uint64_t>(header->e_shoff) + sh_table_size > image_size) {
            LOGE(
                "ElfImage: section header table out of range"
            );
            return false;
        }

        const auto *sections = reinterpret_cast<const ElfW(Shdr) *>(
            reinterpret_cast<uintptr_t>(image) + header->e_shoff
        );

        if (header->e_shstrndx >= header->e_shnum)
            return false;

        const auto &shstr = sections[header->e_shstrndx];

        if (static_cast<uint64_t>(shstr.sh_offset) + shstr.sh_size > image_size) {
            return false;
        }

        const char *section_strings = reinterpret_cast<const char *>(
            reinterpret_cast<uintptr_t>(image) + shstr.sh_offset
        );

        for (size_t i = 0; i < header->e_shnum; ++i) {
            const ElfW(Shdr) &sh = sections[i];

            if (static_cast<uint64_t>(sh.sh_offset) + sh.sh_size > image_size) {
                continue;
            }

            const char *name = section_strings + sh.sh_name;

            switch (sh.sh_type) {
                case SHT_DYNSYM: {
                    if (!debug && !dynsym_) {
                        dynsym_ = reinterpret_cast<const ElfW(Sym) *>(
                            reinterpret_cast<uintptr_t>(image) + sh.sh_offset
                        );

                        dynsym_count_ = sh.sh_size / sh.sh_entsize;

                        const size_t link = sh.sh_link;

                        if (link < header->e_shnum) {
                            const auto &str = sections[link];

                            dynstr_ = reinterpret_cast<const char *>(
                                reinterpret_cast<uintptr_t>(image) + str.sh_offset
                            );
                        }
                    }

                    break;
                }

                case SHT_SYMTAB: {
                    if (!debug && strcmp(name, ".symtab") == 0) {
                        symtab_ = reinterpret_cast<const ElfW(Sym) *>(
                            reinterpret_cast<uintptr_t>(image) + sh.sh_offset
                        );

                        symtab_count_ = sh.sh_size / sh.sh_entsize;

                        const size_t link = sh.sh_link;

                        if (link < header->e_shnum) {
                            const auto &str = sections[link];

                            symtab_str_ = reinterpret_cast<const char *>(
                                reinterpret_cast<uintptr_t>(image) + str.sh_offset
                            );
                        }
                    }

                    if (debug && strcmp(name, ".symtab") == 0) {
                        debug_symtab_ = reinterpret_cast<const ElfW(Sym) *>(
                            reinterpret_cast<uintptr_t>(image) + sh.sh_offset
                        );

                        debug_symtab_count_ = sh.sh_size / sh.sh_entsize;

                        const size_t link = sh.sh_link;

                        if (link < header->e_shnum) {
                            const auto &str = sections[link];

                            debug_symtab_str_ = reinterpret_cast<const char *>(
                                reinterpret_cast<uintptr_t>(image) + str.sh_offset
                            );
                        }
                    }

                    break;
                }

                case SHT_HASH: {
                    if (!debug && !elf_hash_) {
                        const auto *data = reinterpret_cast<const uint32_t *>(
                            reinterpret_cast<uintptr_t>(image) + sh.sh_offset
                        );

                        elf_hash_buckets_ = data[0];
                        elf_hash_chains_ = data[1];
                        elf_hash_data_ = data + 2;
                    }

                    break;
                }

                case SHT_GNU_HASH: {
                    if (!debug && !gnu_hash_) {
                        const auto *data = reinterpret_cast<const uint32_t *>(
                            reinterpret_cast<uintptr_t>(image) + sh.sh_offset
                        );

                        gnu_hash_buckets_ = data[0];
                        gnu_hash_symndx_ = data[1];
                        gnu_hash_bloom_size_ = data[2];
                        gnu_hash_shift_ = data[3];

                        const size_t word_size = sizeof(ElfW(Addr));

                        gnu_hash_bloom_ = reinterpret_cast<const ElfW(Addr) *>(data + 4);

                        gnu_hash_bucket_ = reinterpret_cast<const uint32_t *>(
                            reinterpret_cast<uintptr_t>(gnu_hash_bloom_) +
                            gnu_hash_bloom_size_ * word_size
                        );

                        gnu_hash_chain_ = gnu_hash_bucket_ + gnu_hash_buckets_;

                        gnu_hash_ = true;
                    }

                    break;
                }

                case SHT_PROGBITS: {
                    if (!debug && !bias_valid_ &&
                        (sh.sh_flags & SHF_ALLOC) && sh.sh_addr != 0) {
                        bias_ =
                            static_cast<uintptr_t>(sh.sh_addr) -
                            static_cast<uintptr_t>(sh.sh_offset);

                        bias_valid_ = true;
                    }

                    break;
                }

                default:
                    break;
            }
        }

        return true;
    }

    // ========================================================
    // Find .gnu_debugdata
    // ========================================================

    void FindGnuDebugData()
    {
        if (!main_header_)
            return;

        const auto *sections = PtrOffsetConst<const ElfW(Shdr) *>(
            file_map_,
            main_header_->e_shoff
        );

        const auto &shstr = sections[main_header_->e_shstrndx];

        const char *names = PtrOffsetConst<const char *>(
            file_map_,
            shstr.sh_offset
        );

        for (size_t i = 0; i < main_header_->e_shnum; ++i) {
            const auto &sh = sections[i];

            const char *name = names + sh.sh_name;

            if (strcmp(name, ".gnu_debugdata") == 0) {
                debugdata_offset_ = sh.sh_offset;
                debugdata_size_ = sh.sh_size;
                return;
            }
        }
    }

    // ========================================================
    // GNU debugdata
    // ========================================================

    bool DecompressGnuDebugData()
    {
        /*
         * IMPORTANT:
         *
         * .gnu_debugdata is XZ compressed.
         *
         * Vector uses the Linux kernel xz decoder
         * (<linux/xz.h>) and links the required decoder
         * implementation into its native library.
         *
         * We don't fake this part.
         *
         * If you already copied Vector's xz decoder,
         * connect it here.
         */

#if defined(LSPLANT_HELPER_HAS_XZ)
        return DecompressGnuDebugDataXZ();
#else
        LOGW(
            "ElfImage: .gnu_debugdata exists but "
            "XZ decoder is not compiled in"
        );
        return false;
#endif
    }

#if defined(LSPLANT_HELPER_HAS_XZ)
    bool DecompressGnuDebugDataXZ();
#endif

    // ========================================================
    // ELF hash
    // ========================================================

    static uint32_t ElfHash(std::string_view name)
    {
        uint32_t h = 0;
        uint32_t g = 0;

        for (unsigned char c : name) {
            h = (h << 4) + c;
            g = h & 0xf0000000;

            if (g)
                h ^= g >> 24;

            h &= ~g;
        }

        return h;
    }

    // ========================================================
    // GNU hash
    // ========================================================

    static uint32_t GnuHash(std::string_view name)
    {
        uint32_t h = 5381;

        for (unsigned char c : name) {
            h = h * 33 + c;
        }

        return h;
    }

    // ========================================================
    // dynsym
    // ========================================================

    void *LookupDynsym(std::string_view name) const
    {
        if (!dynsym_ || !dynstr_ || dynsym_count_ == 0) {
            return nullptr;
        }

        /*
         * GNU hash
         */

        if (gnu_hash_) {
            const uint32_t hash = GnuHash(name);

            constexpr size_t bits = sizeof(ElfW(Addr)) * 8;

            const ElfW(Addr) bloom = gnu_hash_bloom_[
                (hash / bits) % gnu_hash_bloom_size_
            ];

            const ElfW(Addr) mask =
                (static_cast<ElfW(Addr)>(1) << (hash % bits)) |
                (static_cast<ElfW(Addr)>(1) << ((hash >> gnu_hash_shift_) % bits));

            if ((bloom & mask) != mask)
                goto elf_hash;

            uint32_t index = gnu_hash_bucket_[
                hash % gnu_hash_buckets_
            ];

            if (index >= gnu_hash_symndx_) {
                while (index < dynsym_count_) {
                    const uint32_t chain = gnu_hash_chain_[
                        index - gnu_hash_symndx_
                    ];

                    if (((chain ^ hash) >> 1) == 0) {
                        const char *sym_name = dynstr_ + dynsym_[index].st_name;

                        if (strcmp(sym_name, std::string(name).c_str()) == 0) {
                            return SymbolAddress(dynsym_[index].st_value);
                        }
                    }

                    if (chain & 1)
                        break;

                    ++index;
                }
            }
        }

    elf_hash:

        /*
         * Traditional ELF hash
         */

        if (elf_hash_ && elf_hash_data_) {
            const uint32_t hash = ElfHash(name);

            uint32_t index = elf_hash_data_[
                hash % elf_hash_buckets_
            ];

            while (index != 0 && index < dynsym_count_) {
                const ElfW(Sym) &sym = dynsym_[index];

                const char *sym_name = dynstr_ + sym.st_name;

                if (strcmp(sym_name, std::string(name).c_str()) == 0) {
                    return SymbolAddress(sym.st_value);
                }

                index = elf_hash_data_[elf_hash_buckets_ + index];
            }
        }

        /*
         * Final dynsym linear fallback.
         *
         * This is intentionally exact matching only.
         */

        for (size_t i = 0; i < dynsym_count_; ++i) {
            const ElfW(Sym) &sym = dynsym_[i];

            if (sym.st_name == 0 || sym.st_value == 0)
                continue;

            const char *sym_name = dynstr_ + sym.st_name;

            if (name == sym_name) {
                return SymbolAddress(sym.st_value);
            }
        }

        return nullptr;
    }

    void *LookupDynsymPrefix(std::string_view prefix) const
    {
        if (!dynsym_ || !dynstr_)
            return nullptr;

        for (size_t i = 0; i < dynsym_count_; ++i) {
            const ElfW(Sym) &sym = dynsym_[i];

            if (sym.st_name == 0 || sym.st_value == 0)
                continue;

            const char *name = dynstr_ + sym.st_name;

            std::string_view current(name);

            if (current.size() >= prefix.size() &&
                current.substr(0, prefix.size()) == prefix) {
                return SymbolAddress(sym.st_value);
            }
        }

        return nullptr;
    }

    // ========================================================
    // .symtab
    // ========================================================

    void *LookupSymtab(std::string_view name) const
    {
        if (!symtab_ || !symtab_str_)
            return nullptr;

        for (size_t i = 0; i < symtab_count_; ++i) {
            const ElfW(Sym) &sym = symtab_[i];

            if (sym.st_name == 0 || sym.st_value == 0)
                continue;

            const unsigned type = ELF_ST_TYPE(sym.st_info);

            if (type != STT_FUNC && type != STT_OBJECT)
                continue;

            const char *sym_name = symtab_str_ + sym.st_name;

            if (name == sym_name) {
                return SymbolAddress(sym.st_value);
            }
        }

        return nullptr;
    }

    void *LookupSymtabPrefix(std::string_view prefix) const
    {
        if (!symtab_ || !symtab_str_)
            return nullptr;

        /*
         * Exact Vector-style semantics:
         *
         * return the first symbol whose name begins
         * with prefix.
         */

        const ElfW(Sym) *best = nullptr;

        for (size_t i = 0; i < symtab_count_; ++i) {
            const ElfW(Sym) &sym = symtab_[i];

            if (sym.st_name == 0 || sym.st_value == 0)
                continue;

            const unsigned type = ELF_ST_TYPE(sym.st_info);

            if (type != STT_FUNC && type != STT_OBJECT)
                continue;

            if (sym.st_size == 0)
                continue;

            const char *name = symtab_str_ + sym.st_name;

            std::string_view current(name);

            if (current.size() >= prefix.size() &&
                current.substr(0, prefix.size()) == prefix) {
                if (!best)
                    best = &sym;
            }
        }

        if (best)
            return SymbolAddress(best->st_value);

        return nullptr;
    }

    // ========================================================
    // debug symtab
    // ========================================================

    void *LookupDebugSymtab(std::string_view name) const
    {
        if (!debug_symtab_ || !debug_symtab_str_)
            return nullptr;

        for (size_t i = 0; i < debug_symtab_count_; ++i) {
            const ElfW(Sym) &sym = debug_symtab_[i];

            if (sym.st_name == 0 || sym.st_value == 0)
                continue;

            const unsigned type = ELF_ST_TYPE(sym.st_info);

            if (type != STT_FUNC && type != STT_OBJECT)
                continue;

            const char *sym_name = debug_symtab_str_ + sym.st_name;

            if (name == sym_name) {
                return DebugSymbolAddress(sym.st_value);
            }
        }

        return nullptr;
    }

    void *LookupDebugSymtabPrefix(std::string_view prefix) const
    {
        if (!debug_symtab_ || !debug_symtab_str_)
            return nullptr;

        for (size_t i = 0; i < debug_symtab_count_; ++i) {
            const ElfW(Sym) &sym = debug_symtab_[i];

            if (sym.st_name == 0 || sym.st_value == 0)
                continue;

            const unsigned type = ELF_ST_TYPE(sym.st_info);

            if (type != STT_FUNC && type != STT_OBJECT)
                continue;

            if (sym.st_size == 0)
                continue;

            const char *name = debug_symtab_str_ + sym.st_name;

            std::string_view current(name);

            if (current.size() >= prefix.size() &&
                current.substr(0, prefix.size()) == prefix) {
                return DebugSymbolAddress(sym.st_value);
            }
        }

        return nullptr;
    }

    // ========================================================
    // Address calculation
    // ========================================================

    void *SymbolAddress(ElfW(Addr) value) const
    {
        if (value == 0)
            return nullptr;

        /*
         * The address in the loaded library is:
         *
         *     load_base + symbol_value - ELF_bias
         *
         * This is required when the first PT_LOAD does not
         * start at file offset zero.
         */

        uintptr_t address = base_ + static_cast<uintptr_t>(value);

        if (bias_valid_) {
            address -= bias_;
        }

        return reinterpret_cast<void *>(address);
    }

    void *DebugSymbolAddress(ElfW(Addr) value) const
    {
        if (value == 0)
            return nullptr;

        /*
         * The debug ELF is only a symbol container.
         *
         * Its st_value corresponds to the original
         * libart ELF virtual address.
         */

        uintptr_t address = base_ + static_cast<uintptr_t>(value);

        if (bias_valid_) {
            address -= bias_;
        }

        return reinterpret_cast<void *>(address);
    }

private:
    std::string wanted_name_;
    std::string path_;
    uintptr_t base_ = 0;

    void *file_map_ = nullptr;
    size_t file_size_ = 0;

    const ElfW(Ehdr) *main_header_ = nullptr;

    // --------------------------------------------------------
    // dynsym
    // --------------------------------------------------------

    const ElfW(Sym) *dynsym_ = nullptr;
    size_t dynsym_count_ = 0;
    const char *dynstr_ = nullptr;

    // --------------------------------------------------------
    // symtab
    // --------------------------------------------------------

    const ElfW(Sym) *symtab_ = nullptr;
    size_t symtab_count_ = 0;
    const char *symtab_str_ = nullptr;

    // --------------------------------------------------------
    // debug symtab
    // --------------------------------------------------------

    const ElfW(Sym) *debug_symtab_ = nullptr;
    size_t debug_symtab_count_ = 0;
    const char *debug_symtab_str_ = nullptr;

    // --------------------------------------------------------
    // ELF hash
    // --------------------------------------------------------

    bool elf_hash_ = false;
    uint32_t elf_hash_buckets_ = 0;
    uint32_t elf_hash_chains_ = 0;
    const uint32_t *elf_hash_data_ = nullptr;

    // --------------------------------------------------------
    // GNU hash
    // --------------------------------------------------------

    bool gnu_hash_ = false;
    uint32_t gnu_hash_buckets_ = 0;
    uint32_t gnu_hash_symndx_ = 0;
    uint32_t gnu_hash_bloom_size_ = 0;
    uint32_t gnu_hash_shift_ = 0;
    const ElfW(Addr) *gnu_hash_bloom_ = nullptr;
    const uint32_t *gnu_hash_bucket_ = nullptr;
    const uint32_t *gnu_hash_chain_ = nullptr;

    // --------------------------------------------------------
    // Bias
    // --------------------------------------------------------

    uintptr_t bias_ = 0;
    bool bias_valid_ = false;

    // --------------------------------------------------------
    // GNU debugdata
    // --------------------------------------------------------

    ElfW(Off) debugdata_offset_ = 0;
    size_t debugdata_size_ = 0;
    std::vector<uint8_t> debugdata_;

    // --------------------------------------------------------
    // State
    // --------------------------------------------------------

    bool valid_ = false;
    size_t symbol_count_ = 0;
    size_t dynsym_count_cached_ = 0;
    size_t symtab_count_cached_ = 0;
    size_t debug_symtab_count_cached_ = 0;
};

#if defined(LSPLANT_HELPER_HAS_XZ)

bool ElfImage::DecompressGnuDebugDataXZ()
{
    if (!file_map_ || debugdata_size_ == 0) {
        return false;
    }

    size_t capacity = debugdata_size_ * 10;
    std::vector<uint8_t> out(capacity);

    lzma_stream strm = LZMA_STREAM_INIT;
    if (lzma_stream_decoder(&strm, UINT64_MAX, 0) != LZMA_OK) {
        LOGE("ElfImage: lzma_stream_decoder init failed");
        return false;
    }

    strm.next_in = static_cast<const uint8_t *>(file_map_) + debugdata_offset_;
    strm.avail_in = debugdata_size_;
    strm.next_out = out.data();
    strm.avail_out = out.size();

    lzma_ret ret = lzma_code(&strm, LZMA_FINISH);

    size_t produced = out.size() - strm.avail_out;
    lzma_end(&strm);

    if (ret != LZMA_STREAM_END) {
        LOGE("ElfImage: xz decompress failed, ret=%d", ret);
        return false;
    }

    out.resize(produced);

    if (!ValidateELF(out.data(), out.size())) {
        LOGE("ElfImage: decompressed data is not a valid ELF");
        return false;
    }

    debugdata_ = std::move(out);

    return ParseHeaders(
        reinterpret_cast<const ElfW(Ehdr) *>(debugdata_.data()),
        debugdata_.data(),
        debugdata_.size(),
        true
    );
}

#endif

// ============================================================
// Symbol cache
// ============================================================

class SymbolCache {
public:
    static SymbolCache &Get()
    {
        static SymbolCache instance;
        return instance;
    }

    void EnsureLoaded()
    {
        std::lock_guard<std::mutex> lock(mutex_);

        if (loaded_)
            return;

        LOGD("SymbolCache: loading libart symbols");

        image_ = std::make_unique<ElfImage>("libart.so");

        if (!image_ || !image_->IsValid()) {
            LOGE("SymbolCache: failed to parse libart");
            image_.reset();
        } else {
            LOGI("SymbolCache: libart parsed successfully");
            image_->DumpSymbolStats();
        }

        loaded_ = true;
    }

    void *GetSymbol(std::string_view name)
    {
        if (!image_)
            return nullptr;

        return image_->GetSymbol(name);
    }

    void *GetPrefix(std::string_view prefix)
    {
        if (!image_)
            return nullptr;

        return image_->GetSymbolPrefix(prefix);
    }

    void Clear()
    {
        std::lock_guard<std::mutex> lock(mutex_);

        image_.reset();
        loaded_ = false;
    }

private:
    SymbolCache() = default;
    ~SymbolCache() = default;

    SymbolCache(const SymbolCache &) = delete;
    SymbolCache &operator=(const SymbolCache &) = delete;

    std::mutex mutex_;
    std::unique_ptr<ElfImage> image_;
    bool loaded_ = false;
};

// ============================================================
// Public symbol resolver
// ============================================================

void *ResolveArtSymbol(std::string_view name)
{
    SymbolCache::Get().EnsureLoaded();

    void *address = SymbolCache::Get().GetSymbol(name);

    if (address) {
        // LOGD(
        //     "LSPlant: resolved '%.*s' => %p",
        //     static_cast<int>(name.size()),
        //     name.data(),
        //     address
        // );

        return address;
    }

    /*
     * IMPORTANT:
     *
     * Do NOT perform fuzzy matching here.
     *
     * Returning an unrelated ART function can corrupt
     * LSPlant's initialization.
     */

    LOGW(
        "LSPlant: unresolved ART symbol '%.*s'",
        static_cast<int>(name.size()),
        name.data()
    );

    return nullptr;
}

void *ResolveArtSymbolPrefix(std::string_view prefix)
{
    SymbolCache::Get().EnsureLoaded();

    void *address = SymbolCache::Get().GetPrefix(prefix);

    if (address) {
        LOGD(
            "LSPlant: resolved prefix '%.*s' => %p",
            static_cast<int>(prefix.size()),
            prefix.data(),
            address
        );

        return address;
    }

    LOGW(
        "LSPlant: unresolved ART symbol prefix '%.*s'",
        static_cast<int>(prefix.size()),
        prefix.data()
    );

    return nullptr;
}

// ============================================================
// MakeInitInfo
// ============================================================

} // anonymous namespace

lsplant::InitInfo MakeInitInfo(
    InlineHooker inline_hooker,
    InlineUnhooker inline_unhooker,
    const char *generated_class_name,
    const char *generated_source_name
)
{
    LOGD("LSPlant: MakeInitInfo called");

    lsplant::InitInfo info{};

    // --------------------------------------------------------
    // Inline hook
    // --------------------------------------------------------

    info.inline_hooker =
        [inline_hooker](
            auto target,
            auto replacement
        ) -> void * {
            if (!inline_hooker)
                return nullptr;

            return inline_hooker(
                reinterpret_cast<void *>(target),
                reinterpret_cast<void *>(replacement)
            );
        };

    // --------------------------------------------------------
    // Inline unhook
    // --------------------------------------------------------

    info.inline_unhooker =
        [inline_unhooker](
            auto target
        ) -> bool {
            if (!inline_unhooker)
                return false;

            return inline_unhooker(
                reinterpret_cast<void *>(target)
            );
        };

    // --------------------------------------------------------
    // ART symbol resolver
    // --------------------------------------------------------

    info.art_symbol_resolver =
        [](
            std::string_view symbol
        ) -> void * {
            return ResolveArtSymbol(symbol);
        };

    // --------------------------------------------------------
    // ART prefix resolver
    // --------------------------------------------------------

    info.art_symbol_prefix_resolver =
        [](
            std::string_view prefix
        ) -> void * {
            return ResolveArtSymbolPrefix(prefix);
        };

    // --------------------------------------------------------
    // Generated Java names
    // --------------------------------------------------------

    info.generated_class_name =
        generated_class_name
            ? generated_class_name
            : "LsplantGenerated";

    info.generated_source_name =
        generated_source_name
            ? generated_source_name
            : "LsplantGeneratedSource";

    LOGD("LSPlant: MakeInitInfo returned");

    return info;
}

// ============================================================
// Init
// ============================================================

bool Init(
    JNIEnv *env,
    InlineHooker inline_hooker,
    InlineUnhooker inline_unhooker,
    const char *generated_class_name,
    const char *generated_source_name
)
{
    if (!env) {
        LOGE("LSPlant: Init called with null JNIEnv");
        return false;
    }

    if (!inline_hooker) {
        LOGE("LSPlant: Init called with null inline_hooker");
        return false;
    }

    if (!inline_unhooker) {
        LOGE("LSPlant: Init called with null inline_unhooker");
        return false;
    }

    LOGI("LSPlant: Init starting");

    lsplant::InitInfo info = MakeInitInfo(
        inline_hooker,
        inline_unhooker,
        generated_class_name,
        generated_source_name
    );

    const bool result = lsplant::Init(env, info);

    if (result) {
        LOGI("LSPlant: lsplant::Init succeeded");
    } else {
        LOGE("LSPlant: lsplant::Init returned failure");
    }

    return result;
}

// ============================================================
// Clear cache
// ============================================================

void ClearArtCache()
{
    LOGI("LSPlant: ClearArtCache called");

    SymbolCache::Get().Clear();
}

} // namespace lsplant_helper