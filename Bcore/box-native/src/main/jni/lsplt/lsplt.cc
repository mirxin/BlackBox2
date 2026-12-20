// Vendored LSPlt 2.1 (LSPosed/LSPlt, LGPL-3.0-or-later), modified:
// CommitHook patches GOT slots in place with a per-page mprotect instead of remapping.
#include "lsplt.hpp"

#include <sys/mman.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <cctype>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "elf_util.hpp"
#include "logging.hpp"

namespace {
inline uintptr_t PageSize()
{
    return static_cast<uintptr_t>(getpagesize());
}

inline auto PageStart(uintptr_t addr)
{
    const uintptr_t page_size = PageSize();
    return reinterpret_cast<char *>(addr / page_size * page_size);
}

struct RegisterInfo {
    dev_t dev;
    ino_t inode;
    std::pair<uintptr_t, uintptr_t> offset_range;
    std::string symbol;
    void *callback;
    void **backup;
};

struct HookInfo : public lsplt::MapInfo {
    std::unique_ptr<Elf> elf;

    [[nodiscard]] bool Match(const RegisterInfo &info) const
    {
        return info.dev == dev && info.inode == inode && offset >= info.offset_range.first &&
               offset < info.offset_range.second;
    }
};

struct SlotUndo {
    uintptr_t addr;
    uintptr_t old_value;
};

bool PatchSlot(uintptr_t addr, uintptr_t value, const HookInfo &info, uintptr_t *backup,
               std::vector<SlotUndo> *undo)
{
    if ((addr & (sizeof(uintptr_t) - 1)) != 0) return false;
    if (!info.is_private || (info.perms & PROT_READ) == 0) return false;
    if (addr < info.start || addr > info.end || info.end - addr < sizeof(uintptr_t)) {
        return false;
    }
    char *const page = PageStart(addr);
    const uintptr_t page_size = PageSize();
    if (reinterpret_cast<uintptr_t>(page) < info.start || info.end < page_size ||
        reinterpret_cast<uintptr_t>(page) > info.end - page_size) {
        return false;
    }
    auto *const slot = reinterpret_cast<uintptr_t *>(addr);
    const uintptr_t old_value = *slot;
    if (old_value == value) return true;
    if (undo != nullptr) undo->push_back({addr, old_value});

    const uint8_t original_perms = info.perms;
    const bool need_writable = (original_perms & PROT_WRITE) == 0;
    if (need_writable &&
        mprotect(page, page_size, original_perms | PROT_READ | PROT_WRITE) != 0) {
        return false;
    }
    if (backup != nullptr) *backup = old_value;
    *slot = value;
    if (need_writable && mprotect(page, page_size, original_perms) != 0) {
        const int saved_errno = errno;
        *slot = old_value;
        if (mprotect(page, page_size, original_perms) != 0) {
            LOGE("restore mprotect(%p) failed: %s", static_cast<void *>(page),
                 strerror(errno));
        }
        errno = saved_errno;
        return false;
    }
    return true;
}

bool AddressInRange(uintptr_t addr, const HookInfo &map, const RegisterInfo &reg)
{
    if (addr < map.start) return false;
    const uintptr_t delta = addr - map.start;
    if (delta > std::numeric_limits<uintptr_t>::max() - map.offset) return false;
    const uintptr_t file_offset = map.offset + delta;
    return file_offset >= reg.offset_range.first && file_offset < reg.offset_range.second;
}

class HookInfos : public std::map<uintptr_t, HookInfo, std::greater<>> {
public:
    static HookInfos ScanHookInfo()
    {
        HookInfos info;
        auto maps = lsplt::MapInfo::Scan();
        for (auto &map : maps) {
            if (!map.is_private || !(map.perms & PROT_READ) || map.path.empty() ||
                map.path[0] == '[') {
                continue;
            }
            const auto start = map.start;
            info.emplace(start, HookInfo{{std::move(map)}, nullptr});
        }
        return info;
    }

    void Filter(const std::list<RegisterInfo> &register_info)
    {
        for (auto iter = begin(); iter != end();) {
            const auto &info = iter->second;
            bool matched = false;
            for (const auto &reg : register_info) {
                if (info.Match(reg)) {
                    matched = true;
                    break;
                }
            }
            if (matched) {
                ++iter;
            } else {
                iter = erase(iter);
            }
        }
    }

    void Merge(HookInfos &old)
    {
        for (auto &info : old) {
            if (auto iter = find(info.first); iter != end()) {
                iter->second = std::move(info.second);
            }
        }
    }

    bool DoHook(std::list<RegisterInfo> &register_info)
    {
        bool res = true;
        for (auto info_iter = rbegin(); info_iter != rend(); ++info_iter) {
            auto &info = info_iter->second;
            for (auto iter = register_info.begin(); iter != register_info.end();) {
                const auto &reg = *iter;
                if (info.offset != reg.offset_range.first || !info.Match(reg)) {
                    ++iter;
                    continue;
                }
                if (!info.elf) {
                    const size_t map_size = info.end > info.start ? info.end - info.start : 0;
                    info.elf = std::make_unique<Elf>(info.start, map_size);
                }
                std::vector<uintptr_t> addrs;
                if (info.elf && info.elf->Valid()) addrs = info.elf->FindPltAddr(reg.symbol);

                bool ok = !addrs.empty();
                std::vector<SlotUndo> undo;
                if (ok) {
                    const uintptr_t callback = reinterpret_cast<uintptr_t>(reg.callback);
                    for (auto addr : addrs) {
                        auto target = lower_bound(addr);
                        if (target == end() || target->second.end <= addr ||
                            target->second.dev != info.dev ||
                            target->second.inode != info.inode ||
                            !AddressInRange(addr, target->second, reg) ||
                            !PatchSlot(addr, callback, target->second,
                                       reinterpret_cast<uintptr_t *>(reg.backup), &undo)) {
                            ok = false;
                            break;
                        }
                    }
                }
                if (!ok) {
                    for (auto it = undo.rbegin(); it != undo.rend(); ++it) {
                        auto target = lower_bound(it->addr);
                        if (target != end() && target->second.end > it->addr) {
                            if (!PatchSlot(it->addr, it->old_value, target->second, nullptr,
                                           nullptr)) {
                                LOGE("rollback slot %p failed: %s",
                                     reinterpret_cast<void *>(it->addr), strerror(errno));
                            }
                        }
                    }
                    if (reg.backup != nullptr) *reg.backup = nullptr;
                    res = false;
                }
                iter = register_info.erase(iter);
            }
        }
        return res;
    }
};

std::mutex &HookMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::list<RegisterInfo> &RegisterInfos()
{
    static std::list<RegisterInfo> infos;
    return infos;
}

HookInfos &HookInfoMap()
{
    static HookInfos info;
    return info;
}
}  // namespace

namespace lsplt::inline v2 {
[[maybe_unused]] std::vector<MapInfo> MapInfo::Scan(std::string_view pid)
{
    constexpr static auto kPermLength = 5;
    constexpr static auto kMapEntry = 7;
    std::vector<MapInfo> info;
    auto path = "/proc/" + std::string{pid} + "/maps";
    auto maps = std::unique_ptr<FILE, decltype(&fclose)>{fopen(path.c_str(), "r"), &fclose};
    if (maps) {
        char *line = nullptr;
        size_t len = 0;
        ssize_t read;
        while ((read = getline(&line, &len, maps.get())) > 0) {
            ssize_t length = read;
            if (length > 0 && line[length - 1] == '\n') line[--length] = '\0';
            uintptr_t start = 0;
            uintptr_t end = 0;
            uintptr_t off = 0;
            ino_t inode = 0;
            unsigned int dev_major = 0;
            unsigned int dev_minor = 0;
            std::array<char, kPermLength> perm{'\0'};
            int path_off = 0;
            if (sscanf(line, "%" PRIxPTR "-%" PRIxPTR " %4s %" PRIxPTR " %x:%x %lu %n%*s",
                       &start, &end, perm.data(), &off, &dev_major, &dev_minor, &inode,
                       &path_off) != kMapEntry) {
                continue;
            }
            size_t pos = path_off < 0 ? 0 : static_cast<size_t>(path_off);
            if (pos > static_cast<size_t>(length)) continue;
            while (pos < static_cast<size_t>(length) &&
                   isspace(static_cast<unsigned char>(line[pos]))) {
                ++pos;
            }
            auto &ref = info.emplace_back(start, end, 0, perm[3] == 'p', off,
                                          static_cast<dev_t>(makedev(dev_major, dev_minor)),
                                          inode, line + pos);
            if (perm[0] == 'r') ref.perms |= PROT_READ;
            if (perm[1] == 'w') ref.perms |= PROT_WRITE;
            if (perm[2] == 'x') ref.perms |= PROT_EXEC;
        }
        free(line);
    }
    return info;
}

[[maybe_unused]] bool RegisterHook(dev_t dev, ino_t inode, std::string_view symbol, void *callback,
                                   void **backup)
{
    if (dev == 0 || inode == 0 || symbol.empty() || !callback) return false;

    const std::unique_lock lock(HookMutex());
    RegisterInfos().emplace_back(dev, inode,
                                 std::pair{std::numeric_limits<uintptr_t>::min(),
                                           std::numeric_limits<uintptr_t>::max()},
                                 std::string{symbol}, callback, backup);
    return true;
}

[[maybe_unused]] bool RegisterHook(dev_t dev, ino_t inode, uintptr_t offset, size_t size,
                                   std::string_view symbol, void *callback, void **backup)
{
    if (dev == 0 || inode == 0 || symbol.empty() || !callback) return false;
    if (offset > std::numeric_limits<uintptr_t>::max() - size) return false;

    const std::unique_lock lock(HookMutex());
    RegisterInfos().emplace_back(dev, inode, std::pair{offset, offset + size},
                                 std::string{symbol}, callback, backup);
    return true;
}

[[maybe_unused]] bool CommitHook()
{
    const std::unique_lock lock(HookMutex());
    if (RegisterInfos().empty()) return true;

    auto new_hook_info = HookInfos::ScanHookInfo();
    if (new_hook_info.empty()) return false;

    new_hook_info.Filter(RegisterInfos());
    if (new_hook_info.empty()) return false;

    new_hook_info.Merge(HookInfoMap());
    HookInfoMap() = std::move(new_hook_info);

    return HookInfoMap().DoHook(RegisterInfos());
}
}  // namespace lsplt::inline v2
