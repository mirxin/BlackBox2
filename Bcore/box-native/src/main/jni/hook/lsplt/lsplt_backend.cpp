#include "lsplt_backend.h"

#include <sys/mman.h>
#include <sys/types.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

// AAR 里的 lsplt.hpp 缺 <cstdint> / <vector>，靠上面几个头补齐。
#include <lsplt.hpp>

#include "hook/self_libraries.h"
#include "log.h"
#include "syscall/syscall_hook.h"
#include "syscall/syscall_scan.h"

namespace box::hook {
namespace {

struct PendingHook {
    const char *symbol = nullptr;
    void *replacement = nullptr;
};

constexpr int kMaxHooks = 256;
constexpr int kMaxElves = 128;
constexpr int kBitmapWords = (kMaxHooks + 63) / 64;

// start 变化说明同一 inode 被 dlclose 后重新 dlopen：新映射没有旧补丁，位图必须清零。
struct KnownElf {
    dev_t dev = 0;
    ino_t inode = 0;
    uintptr_t start = 0;
    uint64_t registered[kBitmapWords] = {};  // 确认提交成功
    uint64_t pending[kBitmapWords] = {};     // 已入 LSPlt 队列、尚未确认
};

std::mutex g_mutex;
PendingHook g_hooks[kMaxHooks];
int g_hook_count = 0;
KnownElf g_elves[kMaxElves];
int g_elf_count = 0;
bool g_ready = false;
bool g_failed = false;  // 观察者注册失败后重试不会变好

bool bit_get(const uint64_t *bits, int index) noexcept {
    return (bits[index / 64] & (uint64_t{1} << (index % 64))) != 0;
}

void bit_set(uint64_t *bits, int index) noexcept {
    bits[index / 64] |= uint64_t{1} << (index % 64);
}

// 只看 offset == 0 的那段：LSPlt 也只在含 ELF 头的那段上找 .rel.plt。
bool is_target_map(const lsplt::MapInfo &entry) noexcept {
    if (!entry.is_private || (entry.perms & PROT_READ) == 0 || entry.offset != 0 ||
        entry.path.empty() || entry.path[0] == '[') {
        return false;
    }
    const std::string path = box::syscall_hook::strip_deleted_suffix(entry.path.c_str());
    const char *slash = strrchr(path.c_str(), '/');
    if (is_self_library(slash != nullptr ? slash + 1 : path.c_str())) {
        return false;
    }
    if constexpr (!config::kPltScopeAll) {
        if (!box::syscall_hook::is_app_so_path(path.c_str())) {
            return false;
        }
    }
    return true;
}

void discover_elves_locked() noexcept {
    const std::vector<lsplt::MapInfo> maps = lsplt::MapInfo::Scan();
    for (const lsplt::MapInfo &entry : maps) {
        if (!is_target_map(entry) || entry.dev == 0 || entry.inode == 0) {
            continue;
        }

        KnownElf *known = nullptr;
        for (int i = 0; i < g_elf_count; ++i) {
            if (g_elves[i].dev == entry.dev && g_elves[i].inode == entry.inode) {
                known = &g_elves[i];
                break;
            }
        }
        if (known != nullptr) {
            if (known->start != entry.start) {
                known->start = entry.start;
                memset(known->registered, 0, sizeof(known->registered));
                memset(known->pending, 0, sizeof(known->pending));
            }
            continue;
        }
        if (g_elf_count >= kMaxElves) {
            LOGW("hook lsplt: ELF table full (%d), %s will not be patched", kMaxElves,
                 entry.path.c_str());
            return;
        }
        KnownElf &elf = g_elves[g_elf_count++];
        elf.dev = entry.dev;
        elf.inode = entry.inode;
        elf.start = entry.start;
    }
}

// LSPlt 的登记队列一次性消费：DoHook 处理完就 erase，与整体提交成败无关。故「交给它了」
// 与「确认改好了」必须分开记；重登记本身幂等（槽值不等于 callback 才写）。
bool commit_locked() noexcept {
    discover_elves_locked();

    for (int e = 0; e < g_elf_count; ++e) {
        KnownElf &elf = g_elves[e];
        memset(elf.pending, 0, sizeof(elf.pending));
        for (int h = 0; h < g_hook_count; ++h) {
            if (bit_get(elf.registered, h)) {
                continue;
            }
            if (lsplt::RegisterHook(elf.dev, elf.inode, g_hooks[h].symbol,
                                    g_hooks[h].replacement, nullptr)) {
                bit_set(elf.pending, h);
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

    if (!lsplt::CommitHook()) {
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
    return true;
}

// 返回 -1 表示表满或参数非法。
int add_hook_locked(const HookInstall &request) noexcept {
    for (int i = 0; i < g_hook_count; ++i) {
        if (g_hooks[i].replacement == reinterpret_cast<void *>(request.replacement) &&
            strcmp(g_hooks[i].symbol, request.symbol) == 0) {
            return i;
        }
    }
    if (g_hook_count >= kMaxHooks) {
        LOGE("hook lsplt: hook table full (%d), %s not installed", kMaxHooks,
             request.symbol);
        return -1;
    }
    g_hooks[g_hook_count].symbol = request.symbol;
    g_hooks[g_hook_count].replacement = reinterpret_cast<void *>(request.replacement);
    return g_hook_count++;
}

// 跑在 dlopen 返回点的调用方线程上。path 只用来提前挡掉自家库。
void on_library_loaded(const char *path) noexcept {
    if (path != nullptr && path[0] != '\0') {
        const std::string name = box::syscall_hook::strip_deleted_suffix(path);
        const char *slash = strrchr(name.c_str(), '/');
        if (is_self_library(slash != nullptr ? slash + 1 : name.c_str())) {
            return;
        }
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_ready || g_hook_count == 0) {
        return;
    }
    (void) commit_locked();
}

bool ensure_initialized() noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_ready) {
        return true;
    }
    if (g_failed) {
        return false;
    }
    if (!box::syscall_hook::register_library_load_observer(&on_library_loaded)) {
        LOGE("hook lsplt: unable to register the library load observer");
        g_failed = true;
        return false;
    }
    g_ready = true;
    return true;
}

}  // namespace

bool lsplt_prepare() noexcept {
    return ensure_initialized();
}

bool lsplt_install(const HookInstall &request, bool *registered) noexcept {
    if (registered != nullptr) {
        *registered = false;
    }
    if (!ensure_initialized()) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    if (add_hook_locked(request) < 0) {
        return false;
    }
    if (registered != nullptr) {
        *registered = true;
    }
    (void) commit_locked();

    // 原始实现取调用方 dlsym 的导出入口，并兜一层自递归保护。
    if (request.publish != nullptr && request.target != nullptr) {
        if (request.target == reinterpret_cast<void *>(request.replacement)) {
            LOGE("hook lsplt: %s: refusing to publish the replacement itself as the "
                 "original implementation",
                 request.symbol);
        } else {
            request.publish(reinterpret_cast<dobby_dummy_func_t>(request.target),
                            request.context);
        }
    }
    return true;
}

}  // namespace box::hook
