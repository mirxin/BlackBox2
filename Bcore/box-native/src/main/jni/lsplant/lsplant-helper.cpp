#include "lsplant-bridge.h"

#include <android/log.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string_view>

#include <lsplant.hpp>

#if defined(LSPLANT_HELPER_HAS_XZ)
#include <lzma.h>
#endif

#define LOG_TAG "LSPlant"
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)

namespace box {
namespace {

// libart.so 里的符号名不一定 NUL 结尾（resolver 拿到的是 std::string_view），
// 模块内部统一用「指针 + 长度」传递，避免为每个名字分配一份副本。
struct Slice {
    const char *data;
    size_t size;
};

Slice SliceOf(const char *text)
{
    Slice slice;
    slice.data = text;
    slice.size = strlen(text);
    return slice;
}

bool SliceEquals(Slice slice, Slice other)
{
    return slice.size == other.size && memcmp(slice.data, other.data, slice.size) == 0;
}

bool SliceHasPrefix(Slice text, Slice prefix)
{
    return text.size >= prefix.size && memcmp(text.data, prefix.data, prefix.size) == 0;
}

// text 为 NUL 结尾，needle 可含任意字节；返回首次出现的位置，找不到返回 nullptr。
const char *FindSlice(const char *text, Slice needle)
{
    const size_t text_size = strlen(text);
    if (needle.size == 0) return text;
    if (needle.size > text_size) return nullptr;
    const char *last = text + text_size - needle.size;
    for (const char *cursor = text; cursor <= last; ++cursor) {
        if (memcmp(cursor, needle.data, needle.size) == 0) return cursor;
    }
    return nullptr;
}

char *DupString(const char *text, size_t size)
{
    char *copy = static_cast<char *>(malloc(size + 1));
    if (copy == nullptr) return nullptr;
    memcpy(copy, text, size);
    copy[size] = '\0';
    return copy;
}

// ===========================================================================
// ELF 镜像：定位已加载的 so，mmap 出来解析动/静态符号表（含 .gnu_debugdata）
// ===========================================================================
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

    // wanted_name 是文件名（libart.so），不是路径。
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
    // -----------------------------------------------------------------------
    // 模块定位
    // -----------------------------------------------------------------------

    struct LinkerQuery {
        Slice wanted;
        char *path;
        uintptr_t base;
        bool found;
    };

    static int LinkerCallback(struct dl_phdr_info *info, size_t, void *data)
    {
        LinkerQuery *query = static_cast<LinkerQuery *>(data);
        if (info == nullptr || info->dlpi_name == nullptr || info->dlpi_name[0] == '\0') {
            return 0;
        }
        if (FindSlice(info->dlpi_name, query->wanted) == nullptr) return 0;

        const ElfW(Phdr) *first_load = nullptr;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
            if (ph->p_type != PT_LOAD) continue;
            if (first_load == nullptr || ph->p_vaddr < first_load->p_vaddr) first_load = ph;
        }
        if (first_load == nullptr) return 0;

        // dlpi_addr 是装载基址，但首个 PT_LOAD 的 p_vaddr 未必等于 p_offset，
        // 所以 base = dlpi_addr + p_vaddr - p_offset。
        char *path = DupString(info->dlpi_name, strlen(info->dlpi_name));
        if (path == nullptr) return 0;

        free(query->path);
        query->path = path;
        query->base = static_cast<uintptr_t>(info->dlpi_addr) +
                      static_cast<uintptr_t>(first_load->p_vaddr) -
                      static_cast<uintptr_t>(first_load->p_offset);
        query->found = true;

        const char *base_name = strrchr(info->dlpi_name, '/');
        base_name = base_name != nullptr ? base_name + 1 : info->dlpi_name;
        // 同名模块优先返回，否则继续遍历（两者都接受时保留最后一个）。
        return SliceEquals(SliceOf(base_name), query->wanted) ? 1 : 0;
    }

    bool FindInLinker(const char *wanted_name)
    {
        LinkerQuery query;
        query.wanted = SliceOf(wanted_name);
        query.path = nullptr;
        query.base = 0;
        query.found = false;

        dl_iterate_phdr(&LinkerCallback, &query);

        if (!query.found) {
            free(query.path);
            return false;
        }
        path_ = query.path;
        base_ = query.base;
        return true;
    }

    // -----------------------------------------------------------------------
    // mmap
    // -----------------------------------------------------------------------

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
        if (st.st_size <= 0) {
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

    // -----------------------------------------------------------------------
    // ELF 校验 / 解析
    // -----------------------------------------------------------------------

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

        // .gnu_debugdata 是 xz 压缩的裸 ELF，只含被 strip 掉的符号表。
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
        if (header == nullptr || image == nullptr) return false;
        if (header->e_shoff == 0 || header->e_shnum == 0) return false;

        const size_t sh_table_size = static_cast<size_t>(header->e_shnum) *
                                     static_cast<size_t>(header->e_shentsize);
        if (static_cast<uint64_t>(header->e_shoff) + sh_table_size > image_size) {
            LOGE("ElfImage: section header table out of range");
            return false;
        }

        const uintptr_t image_address = reinterpret_cast<uintptr_t>(image);
        const ElfW(Shdr) *sections =
                reinterpret_cast<const ElfW(Shdr) *>(image_address + header->e_shoff);

        if (header->e_shstrndx >= header->e_shnum) return false;
        const ElfW(Shdr) &shstr = sections[header->e_shstrndx];
        if (static_cast<uint64_t>(shstr.sh_offset) + shstr.sh_size > image_size) return false;

        const char *section_strings =
                reinterpret_cast<const char *>(image_address + shstr.sh_offset);

        for (size_t i = 0; i < header->e_shnum; ++i) {
            const ElfW(Shdr) &sh = sections[i];
            if (static_cast<uint64_t>(sh.sh_offset) + sh.sh_size > image_size) continue;

            const char *name = section_strings + sh.sh_name;
            const uintptr_t section_address = image_address + sh.sh_offset;

            switch (sh.sh_type) {
                case SHT_DYNSYM:
                    if (debug || dynsym_ != nullptr) break;
                    dynsym_ = reinterpret_cast<const ElfW(Sym) *>(section_address);
                    dynsym_count_ = sh.sh_size / sh.sh_entsize;
                    if (sh.sh_link < header->e_shnum) {
                        const ElfW(Shdr) &str = sections[sh.sh_link];
                        dynstr_ = reinterpret_cast<const char *>(image_address + str.sh_offset);
                    }
                    break;

                case SHT_SYMTAB:
                    if (strcmp(name, ".symtab") != 0) break;
                    if (!debug) {
                        symtab_ = reinterpret_cast<const ElfW(Sym) *>(section_address);
                        symtab_count_ = sh.sh_size / sh.sh_entsize;
                        if (sh.sh_link < header->e_shnum) {
                            const ElfW(Shdr) &str = sections[sh.sh_link];
                            symtab_str_ = reinterpret_cast<const char *>(image_address +
                                                                        str.sh_offset);
                        }
                    } else {
                        debug_symtab_ = reinterpret_cast<const ElfW(Sym) *>(section_address);
                        debug_symtab_count_ = sh.sh_size / sh.sh_entsize;
                        if (sh.sh_link < header->e_shnum) {
                            const ElfW(Shdr) &str = sections[sh.sh_link];
                            debug_symtab_str_ =
                                    reinterpret_cast<const char *>(image_address + str.sh_offset);
                        }
                    }
                    break;

                case SHT_HASH:
                    if (debug || elf_hash_ != nullptr) break;
                    elf_hash_ = reinterpret_cast<const uint32_t *>(section_address);
                    elf_hash_buckets_ = elf_hash_[0];
                    elf_hash_data_ = elf_hash_ + 2;
                    break;

                case SHT_GNU_HASH: {
                    if (debug || gnu_hash_) break;
                    const uint32_t *data = reinterpret_cast<const uint32_t *>(section_address);
                    gnu_hash_buckets_ = data[0];
                    gnu_hash_symndx_ = data[1];
                    gnu_hash_bloom_size_ = data[2];
                    gnu_hash_shift_ = data[3];
                    gnu_hash_bloom_ = reinterpret_cast<const ElfW(Addr) *>(data + 4);
                    gnu_hash_bucket_ = reinterpret_cast<const uint32_t *>(
                            reinterpret_cast<uintptr_t>(gnu_hash_bloom_) +
                            gnu_hash_bloom_size_ * sizeof(ElfW(Addr)));
                    gnu_hash_chain_ = gnu_hash_bucket_ + gnu_hash_buckets_;
                    gnu_hash_ = true;
                    break;
                }

                case SHT_PROGBITS:
                    if (debug || bias_valid_ || (sh.sh_flags & SHF_ALLOC) == 0) break;
                    if (sh.sh_addr == 0) break;
                    bias_ = static_cast<uintptr_t>(sh.sh_addr) -
                            static_cast<uintptr_t>(sh.sh_offset);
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
        if (main_header_ == nullptr) return;

        const uintptr_t file_address = reinterpret_cast<uintptr_t>(file_map_);
        const ElfW(Shdr) *sections =
                reinterpret_cast<const ElfW(Shdr) *>(file_address + main_header_->e_shoff);
        const ElfW(Shdr) &shstr = sections[main_header_->e_shstrndx];
        const char *names = reinterpret_cast<const char *>(file_address + shstr.sh_offset);

        for (size_t i = 0; i < main_header_->e_shnum; ++i) {
            const ElfW(Shdr) &sh = sections[i];
            if (strcmp(names + sh.sh_name, ".gnu_debugdata") != 0) continue;
            debugdata_offset_ = sh.sh_offset;
            debugdata_size_ = sh.sh_size;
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
        if (file_map_ == nullptr || debugdata_size_ == 0) return false;

        const size_t capacity = debugdata_size_ * 10;
        uint8_t *out = static_cast<uint8_t *>(malloc(capacity));
        if (out == nullptr) return false;

        lzma_stream stream = LZMA_STREAM_INIT;
        if (lzma_stream_decoder(&stream, UINT64_MAX, 0) != LZMA_OK) {
            LOGE("ElfImage: lzma_stream_decoder init failed");
            free(out);
            return false;
        }

        stream.next_in = static_cast<const uint8_t *>(file_map_) + debugdata_offset_;
        stream.avail_in = debugdata_size_;
        stream.next_out = out;
        stream.avail_out = capacity;

        const lzma_ret ret = lzma_code(&stream, LZMA_FINISH);
        const size_t produced = capacity - stream.avail_out;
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
        return ParseHeaders(reinterpret_cast<const ElfW(Ehdr) *>(debugdata_), debugdata_,
                            debugdata_len_, true);
    }
#endif

    // -----------------------------------------------------------------------
    // 哈希
    // -----------------------------------------------------------------------

    static uint32_t ElfHash(Slice name)
    {
        uint32_t hash = 0;
        for (size_t i = 0; i < name.size; ++i) {
            const unsigned char c = static_cast<unsigned char>(name.data[i]);
            hash = (hash << 4) + c;
            const uint32_t high = hash & 0xf0000000;
            if (high != 0) hash ^= high >> 24;
            hash &= ~high;
        }
        return hash;
    }

    static uint32_t GnuHash(Slice name)
    {
        uint32_t hash = 5381;
        for (size_t i = 0; i < name.size; ++i) {
            hash = hash * 33 + static_cast<unsigned char>(name.data[i]);
        }
        return hash;
    }

    // -----------------------------------------------------------------------
    // dynsym
    // -----------------------------------------------------------------------

    // 先走 GNU hash，再走传统 ELF hash；两者都只做精确匹配。
    void *LookupDynsymHash(Slice name) const
    {
        if (gnu_hash_) {
            const uint32_t hash = GnuHash(name);
            const size_t bits = sizeof(ElfW(Addr)) * 8;
            const ElfW(Addr) bloom = gnu_hash_bloom_[(hash / bits) % gnu_hash_bloom_size_];
            const ElfW(Addr) mask = (static_cast<ElfW(Addr)>(1) << (hash % bits)) |
                                    (static_cast<ElfW(Addr)>(1) << ((hash >> gnu_hash_shift_) %
                                                                   bits));
            if ((bloom & mask) == mask) {
                uint32_t index = gnu_hash_bucket_[hash % gnu_hash_buckets_];
                while (index >= gnu_hash_symndx_ && index < dynsym_count_) {
                    const uint32_t chain = gnu_hash_chain_[index - gnu_hash_symndx_];
                    if (((chain ^ hash) >> 1) == 0) {
                        const char *symbol_name = dynstr_ + dynsym_[index].st_name;
                        if (SliceEquals(SliceOf(symbol_name), name)) {
                            return SymbolAddress(dynsym_[index].st_value);
                        }
                    }
                    if (chain & 1) break;
                    ++index;
                }
            }
        }

        if (elf_hash_ != nullptr && elf_hash_data_ != nullptr) {
            const uint32_t hash = ElfHash(name);
            uint32_t index = elf_hash_data_[hash % elf_hash_buckets_];
            while (index != 0 && index < dynsym_count_) {
                const ElfW(Sym) &symbol = dynsym_[index];
                const char *symbol_name = dynstr_ + symbol.st_name;
                if (SliceEquals(SliceOf(symbol_name), name)) {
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

        for (size_t i = 0; i < dynsym_count_; ++i) {
            const ElfW(Sym) &symbol = dynsym_[i];
            if (symbol.st_name == 0 || symbol.st_value == 0) continue;
            if (SliceEquals(SliceOf(dynstr_ + symbol.st_name), name)) {
                return SymbolAddress(symbol.st_value);
            }
        }
        return nullptr;
    }

    void *LookupDynsymPrefix(Slice prefix) const
    {
        if (dynsym_ == nullptr || dynstr_ == nullptr) return nullptr;

        for (size_t i = 0; i < dynsym_count_; ++i) {
            const ElfW(Sym) &symbol = dynsym_[i];
            if (symbol.st_name == 0 || symbol.st_value == 0) continue;
            const char *name = dynstr_ + symbol.st_name;
            if (SliceHasPrefix(SliceOf(name), prefix)) return SymbolAddress(symbol.st_value);
        }
        return nullptr;
    }

    // -----------------------------------------------------------------------
    // .symtab
    // -----------------------------------------------------------------------

    void *LookupSymtab(Slice name) const
    {
        if (symtab_ == nullptr || symtab_str_ == nullptr) return nullptr;

        for (size_t i = 0; i < symtab_count_; ++i) {
            const ElfW(Sym) &symbol = symtab_[i];
            if (symbol.st_name == 0 || symbol.st_value == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            if (SliceEquals(SliceOf(symtab_str_ + symbol.st_name), name)) {
                return SymbolAddress(symbol.st_value);
            }
        }
        return nullptr;
    }

    void *LookupSymtabPrefix(Slice prefix) const
    {
        if (symtab_ == nullptr || symtab_str_ == nullptr) return nullptr;

        // 与 Vector 一致：取第一个名字以 prefix 开头且有大小的函数/对象符号。
        for (size_t i = 0; i < symtab_count_; ++i) {
            const ElfW(Sym) &symbol = symtab_[i];
            if (symbol.st_name == 0 || symbol.st_value == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            if (symbol.st_size == 0) continue;
            if (!SliceHasPrefix(SliceOf(symtab_str_ + symbol.st_name), prefix)) continue;
            return SymbolAddress(symbol.st_value);
        }
        return nullptr;
    }

    // -----------------------------------------------------------------------
    // debug symtab
    // -----------------------------------------------------------------------

    void *LookupDebugSymtab(Slice name) const
    {
        if (debug_symtab_ == nullptr || debug_symtab_str_ == nullptr) return nullptr;

        for (size_t i = 0; i < debug_symtab_count_; ++i) {
            const ElfW(Sym) &symbol = debug_symtab_[i];
            if (symbol.st_name == 0 || symbol.st_value == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            if (SliceEquals(SliceOf(debug_symtab_str_ + symbol.st_name), name)) {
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
            if (symbol.st_name == 0 || symbol.st_value == 0) continue;
            const unsigned type = ELF_ST_TYPE(symbol.st_info);
            if (type != STT_FUNC && type != STT_OBJECT) continue;
            if (symbol.st_size == 0) continue;
            if (SliceHasPrefix(SliceOf(debug_symtab_str_ + symbol.st_name), prefix)) {
                return SymbolAddress(symbol.st_value);
            }
        }
        return nullptr;
    }

    // -----------------------------------------------------------------------
    // 地址换算
    // -----------------------------------------------------------------------

    // 装载地址 = base + st_value - bias。首个 PT_LOAD 不从文件偏移 0 开始时 bias 才非零。
    void *SymbolAddress(ElfW(Addr) value) const
    {
        if (value == 0) return nullptr;
        uintptr_t address = base_ + static_cast<uintptr_t>(value);
        if (bias_valid_) address -= bias_;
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

    const ElfW(Sym) *symtab_ = nullptr;
    size_t symtab_count_ = 0;
    const char *symtab_str_ = nullptr;

    const ElfW(Sym) *debug_symtab_ = nullptr;
    size_t debug_symtab_count_ = 0;
    const char *debug_symtab_str_ = nullptr;

    const uint32_t *elf_hash_ = nullptr;
    uint32_t elf_hash_buckets_ = 0;
    const uint32_t *elf_hash_data_ = nullptr;

    bool gnu_hash_ = false;
    uint32_t gnu_hash_buckets_ = 0;
    uint32_t gnu_hash_symndx_ = 0;
    uint32_t gnu_hash_bloom_size_ = 0;
    uint32_t gnu_hash_shift_ = 0;
    const ElfW(Addr) *gnu_hash_bloom_ = nullptr;
    const uint32_t *gnu_hash_bucket_ = nullptr;
    const uint32_t *gnu_hash_chain_ = nullptr;

    uintptr_t bias_ = 0;
    bool bias_valid_ = false;

    ElfW(Off) debugdata_offset_ = 0;
    size_t debugdata_size_ = 0;
    uint8_t *debugdata_ = nullptr;
    // 只在 LSPLANT_HELPER_HAS_XZ 分支里读写（DecompressGnuDebugDataXZ）。
    // 未定义该宏时它是死字段，clang 的 -Wunused-private-field 会告警 —— 那是原本就存在
    // 的噪声（真实构建在 CMakeLists.txt 里总是带 -DLSPLANT_HELPER_HAS_XZ），这里加
    // [[maybe_unused]] 只是让不带该宏的语法检查也保持零输出，不改变任何代码生成。
    [[maybe_unused]] size_t debugdata_len_ = 0;

};

// ===========================================================================
// libart 符号缓存
// ===========================================================================

std::mutex g_cache_mutex;
ElfImage *g_cache_image = nullptr;
bool g_cache_loaded = false;

void EnsureCacheLoaded()
{
    std::lock_guard<std::mutex> lock(g_cache_mutex);
    if (g_cache_loaded) return;
    g_cache_loaded = true;

    ElfImage *image = new ElfImage();
    if (!image->Load("libart.so")) {
        LOGE("symbol cache: failed to parse libart");
        delete image;
        return;
    }
    g_cache_image = image;
}

// 不做模糊匹配：返回一个不相关的 ART 函数会破坏 lsplant 的初始化。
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

// lsplant::InitInfo 的 resolver 签名固定为 std::function<void *(std::string_view)>，
// 这里只做一次 Slice 转换；模块内部其余部分不接触 string_view。
void *ArtSymbolResolverThunk(std::string_view name)
{
    Slice slice;
    slice.data = name.data();
    slice.size = name.size();
    return ResolveArtSymbol(slice);
}

void *ArtSymbolPrefixResolverThunk(std::string_view prefix)
{
    Slice slice;
    slice.data = prefix.data();
    slice.size = prefix.size();
    return ResolveArtSymbolPrefix(slice);
}

// C: 旧实现直接把自己的 InlineHooker / InlineUnhooker typedef 填进 InitInfo
//    （两者都是裸函数指针，std::function 的转换构造即可接纳）。现在入参来自 C 侧的
//    box_lsplant_inline_hooker_t / box_lsplant_inline_unhooker_t，类型逐字一致，
//    因此这里只是把 typedef 名字换掉，赋值语义不变。
void BuildInitInfo(lsplant::InitInfo *info, box_lsplant_inline_hooker_t inline_hooker,
                   box_lsplant_inline_unhooker_t inline_unhooker,
                   const char *generated_class_name, const char *generated_source_name)
{
    // C: 裸函数指针赋给 std::function 在 C++ 里是隐式转换（等价于无捕获的捕获列表）。
    info->inline_hooker = inline_hooker;
    info->inline_unhooker = inline_unhooker;
    info->art_symbol_resolver = ArtSymbolResolverThunk;
    info->art_symbol_prefix_resolver = ArtSymbolPrefixResolverThunk;

    info->generated_class_name = generated_class_name != nullptr ? generated_class_name
                                                                 : "LsplantGenerated";
    info->generated_source_name = generated_source_name != nullptr ? generated_source_name
                                                                   : "LsplantGeneratedSource";
}

}  // namespace

}  // namespace box

// C: 旧实现在头里声明为 box::LsplantHelper::Init（类的静态成员函数，C++ 名字修饰后
//    是 _ZN3box13LsplantHelper4InitE...，无法从 C 调用）。现在改成 extern "C"，符号名
//    就是 box_lsplant_init，C 侧按 lsplant-bridge.h 的声明直接链接。
//
// 参数与行为逐项保持：
//   * env == nullptr -> 记 ERROR 后返回 false（lsplant 内部会崩，不能放它进去）；
//   * hooker / unhooker 任一为 nullptr -> 记 ERROR 后返回 false（lsplant 要求非空）；
//   * 生成的桩类名 / 来源名传 NULL 时用 BuildInitInfo 里的默认名；
//   * lsplant::Init 返回 false 只记一条 ERROR，返回值原样透传（调用方 JNI_OnLoad
//     只打日志，不中断其余初始化）。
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

    lsplant::InitInfo info = {};
    box::BuildInitInfo(&info, inline_hooker, inline_unhooker, generated_class_name,
                       generated_source_name);

    const bool result = lsplant::Init(env, info);
    if (!result) LOGE("LSPlant: lsplant::Init returned failure");
    return result;
}
