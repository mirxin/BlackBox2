#include "lsplt.hpp"

#include <sys/mman.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <array>
#include <cinttypes>
#include <list>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

#include "elf_util.hpp"
#include "logging.hpp"

namespace {
// 页大小按需查询，不能做成命名空间作用域的 `const uintptr_t`：它会带动态初始化，
// 而 libvmpreload 的 vm_preload_init 是 .init_array 中段的 constructor，早于本
// 翻译单元的 C++ 静态构造器运行。preload 路径（非 Java 子进程的构造函数）调用
// RegisterHook/CommitHook 时，命名空间作用域的对象全部还是零值。
inline uintptr_t PageSize() {
    return static_cast<uintptr_t>(getpagesize());
}

inline auto PageStart(uintptr_t addr) {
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
    [[nodiscard]] bool Match(const RegisterInfo &info) const {
        return info.dev == dev && info.inode == inode && offset >= info.offset_range.first &&
               offset < info.offset_range.second;
    }
};

class HookInfos : public std::map<uintptr_t, HookInfo, std::greater<>> {
public:
    static auto ScanHookInfo() {
        HookInfos info;
        auto maps = lsplt::MapInfo::Scan();
        for (auto &map : maps) {
            // we basically only care about r-?p entry
            // and for offset == 0 it's an ELF header
            // and for offset != 0 it's what we hook
            // both of them should not be xom
            if (!map.is_private || !(map.perms & PROT_READ) || map.path.empty() ||
                map.path[0] == '[') {
                continue;
            }
            const auto start = map.start;
            info.emplace(start, HookInfo{{std::move(map)}, nullptr});
        }
        return info;
    }

    // filter out ignored
    void Filter(const std::list<RegisterInfo> &register_info) {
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
                LOGV("Match hook info %s:%lu %" PRIxPTR " %" PRIxPTR "-%" PRIxPTR,
                     iter->second.path.data(), iter->second.inode, iter->second.start,
                     iter->second.end, iter->second.offset);
                ++iter;
            } else {
                iter = erase(iter);
            }
        }
    }

    void Merge(HookInfos &old) {
        // merge with old map info
        for (auto &info : old) {
            if (auto iter = find(info.first); iter != end()) {
                iter->second = std::move(info.second);
            }
        }
    }

    bool DoHook(uintptr_t addr, uintptr_t callback, uintptr_t *backup) {
        LOGV("Hooking %p", reinterpret_cast<void *>(addr));
        auto iter = lower_bound(addr);
        if (iter == end()) return false;
        // iter.first < addr
        auto &info = iter->second;
        if (info.end <= addr) return false;
        // 原地改 GOT 槽，不复制/搬移整个 mapping。
        //
        // 上游 LSPlt 会先把 file mapping mremap 到 backup 地址、原地址换成匿名副本：
        // 这对运行中的 ART JIT 线程和检查 /proc/self/maps 的访客（例如 libc 完整性
        // 校验里 start - offset 算 load bias）都是致命的 —— 映射布局被改掉后，
        // 访客会算出错误基址并读 PROT_NONE 页。这里只在写入的单个页面临时加写权限，
        // 写完恢复原权限，所有 mapping 的 start/offset/path 保持不变。
        auto *const page = PageStart(addr);
        const auto original_perms = info.perms;
        const bool need_writable = (original_perms & PROT_WRITE) == 0;
        if (need_writable &&
            mprotect(page, PageSize(), original_perms | PROT_READ | PROT_WRITE) != 0) {
            return false;
        }
        auto *the_addr = reinterpret_cast<uintptr_t *>(addr);
        auto the_backup = *the_addr;
        if (*the_addr != callback) {
            *the_addr = callback;
            if (backup) *backup = the_backup;
        }
        if (need_writable) {
            mprotect(page, PageSize(), original_perms);
        }
        return true;
    }

    bool DoHook(std::list<RegisterInfo> &register_info) {
        bool res = true;
        for (auto info_iter = rbegin(); info_iter != rend(); ++info_iter) {
            auto &info = info_iter->second;
            for (auto iter = register_info.begin(); iter != register_info.end();) {
                const auto &reg = *iter;
                if (info.offset != iter->offset_range.first || !info.Match(reg)) {
                    ++iter;
                    continue;
                }
                if (!info.elf) info.elf = std::make_unique<Elf>(info.start);
                if (info.elf && info.elf->Valid()) {
                    LOGD("Hooking %s", iter->symbol.data());
                    for (auto addr : info.elf->FindPltAddr(reg.symbol)) {
                        res = DoHook(addr, reinterpret_cast<uintptr_t>(reg.callback),
                                     reinterpret_cast<uintptr_t *>(reg.backup)) &&
                              res;
                    }
                }
                iter = register_info.erase(iter);
            }
        }
        return res;
    }

};

// 以下三个全局状态都是函数内静态（惰性构造）：Java 进程里 vm_preload_init 因
// BOX_VPID 未设置而跳过，之后由 box_preload_run() 使用；non-Java exec 子进程里
// 它是 .init_array 中的 constructor，先于 `_GLOBAL__sub_I_lsplt.cc` 执行。直接
// 访问命名空间作用域的 std::list / map 会拿到未构造的零值对象，emplace_back
// 立刻在写 sentinel 指针时 SIGSEGV（fault addr 0x8）。
std::mutex &HookMutex() {
    static std::mutex mutex;
    return mutex;
}

std::list<RegisterInfo> &RegisterInfos() {
    static std::list<RegisterInfo> infos;
    return infos;
}

HookInfos &HookInfoMap() {
    static HookInfos info;
    return info;
}
}  // namespace

namespace lsplt::inline v2 {
[[maybe_unused]] std::vector<MapInfo> MapInfo::Scan(std::string_view pid) {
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
            line[read - 1] = '\0';
            uintptr_t start = 0;
            uintptr_t end = 0;
            uintptr_t off = 0;
            ino_t inode = 0;
            unsigned int dev_major = 0;
            unsigned int dev_minor = 0;
            std::array<char, kPermLength> perm{'\0'};
            int path_off;
            if (sscanf(line, "%" PRIxPTR "-%" PRIxPTR " %4s %" PRIxPTR " %x:%x %lu %n%*s", &start,
                       &end, perm.data(), &off, &dev_major, &dev_minor, &inode,
                       &path_off) != kMapEntry) {
                continue;
            }
            while (path_off < read && isspace(line[path_off])) path_off++;
            auto &ref = info.emplace_back(start, end, 0, perm[3] == 'p', off,
                                          static_cast<dev_t>(makedev(dev_major, dev_minor)), inode,
                                          line + path_off);
            if (perm[0] == 'r') ref.perms |= PROT_READ;
            if (perm[1] == 'w') ref.perms |= PROT_WRITE;
            if (perm[2] == 'x') ref.perms |= PROT_EXEC;
        }
        free(line);
    }
    return info;
}

[[maybe_unused]] bool RegisterHook(dev_t dev, ino_t inode, std::string_view symbol, void *callback,
                                   void **backup) {
    if (dev == 0 || inode == 0 || symbol.empty() || !callback) return false;

    const std::unique_lock lock(HookMutex());
    static_assert(std::numeric_limits<uintptr_t>::min() == 0);
    static_assert(std::numeric_limits<uintptr_t>::max() == -1);
    [[maybe_unused]] const auto &info = RegisterInfos().emplace_back(
        dev, inode,
        std::pair{std::numeric_limits<uintptr_t>::min(), std::numeric_limits<uintptr_t>::max()},
        std::string{symbol}, callback, backup);

    LOGV("RegisterHook %lu %s", info.inode, info.symbol.data());
    return true;
}

[[maybe_unused]] bool RegisterHook(dev_t dev, ino_t inode, uintptr_t offset, size_t size,
                                   std::string_view symbol, void *callback, void **backup) {
    if (dev == 0 || inode == 0 || symbol.empty() || !callback) return false;

    const std::unique_lock lock(HookMutex());
    static_assert(std::numeric_limits<uintptr_t>::min() == 0);
    static_assert(std::numeric_limits<uintptr_t>::max() == -1);
    [[maybe_unused]] const auto &info = RegisterInfos().emplace_back(
        dev, inode, std::pair{offset, offset + size}, std::string{symbol}, callback, backup);

    LOGV("RegisterHook %lu %" PRIxPTR "-%" PRIxPTR " %s", info.inode, info.offset_range.first,
         info.offset_range.second, info.symbol.data());
    return true;
}

[[maybe_unused]] bool CommitHook() {
    const std::unique_lock lock(HookMutex());
    if (RegisterInfos().empty()) return true;

    auto new_hook_info = HookInfos::ScanHookInfo();
    if (new_hook_info.empty()) return false;

    new_hook_info.Filter(RegisterInfos());

    new_hook_info.Merge(HookInfoMap());
    // update to new map info
    HookInfoMap() = std::move(new_hook_info);

    return HookInfoMap().DoHook(RegisterInfos());
}

}  // namespace lsplt::inline v2
