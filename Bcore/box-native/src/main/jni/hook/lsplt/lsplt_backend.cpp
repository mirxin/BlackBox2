#include "lsplt_backend.h"

#include <sys/mman.h>
#include <sys/types.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

// AAR 里的 lsplt.hpp 少 include 了 <cstdint> / <vector>（MapInfo 用了 uintptr_t 与
// std::vector），靠上面几个头补齐。
#include <lsplt.hpp>

#include "hook/self_libraries.h"
#include "log.h"
#include "syscall/syscall_hook.h"
#include "syscall/syscall_scan.h"

namespace box::hook {
namespace {

// 一次 PLT 安装的长期记录。symbol 是字符串字面量、replacement 是常驻函数地址，
// 两者都活到进程结束，这里只存裸指针。
struct PendingHook {
    const char *symbol = nullptr;
    void *replacement = nullptr;
};

// io 一张表约 100 个符号，其余模块各几个，256 足够。超了要报错而不是悄悄丢：
// 丢掉的那条会静默不生效。
constexpr int kMaxPendingHooks = 256;
constexpr int kMaxKnownElves = 128;
constexpr int kRegisteredWords = (kMaxPendingHooks + 63) / 64;

// 一个被登记过的目标 ELF。键是 LSPlt 自己的 (dev, inode)；start 是它 offset == 0
// 那段映射的起点，用来发现「同一个 inode 被 dlclose 后又重新 dlopen」—— 那是一个新的
// 映射，旧补丁已经不在了，registered 位图必须清零重来。
struct KnownElf {
    dev_t dev = 0;
    ino_t inode = 0;
    uintptr_t start = 0;
    // registered：已经提交成功的 (ELF, hook) 组合，不再重复登记。
    // pending：本轮已经交给 LSPlt 的登记队列、但还没确认提交成功的组合。提交失败时
    // 直接丢掉 pending（不并进 registered），下一次加载会重新登记一遍。
    uint64_t registered[kRegisteredWords] = {};
    uint64_t pending[kRegisteredWords] = {};
};

std::mutex g_mutex;
PendingHook g_hooks[kMaxPendingHooks];
int g_hook_count = 0;
KnownElf g_elves[kMaxKnownElves];
int g_elf_count = 0;
bool g_ready = false;
// 失败一次就不再重试：加载观察者表满只可能是进程里已经堆了 4 个观察者，重试不会变好，
// 而每次 install 都重试会打一串重复的 LOGE。
bool g_failed = false;

bool hook_registered_on(const KnownElf &elf, int index) noexcept {
    return (elf.registered[index / 64] & (uint64_t{1} << (index % 64))) != 0;
}

void mark_hook_registered(KnownElf *elf, int index) noexcept {
    elf->registered[index / 64] |= uint64_t{1} << (index % 64);
}

bool hook_pending_on(const KnownElf &elf, int index) noexcept {
    return (elf.pending[index / 64] & (uint64_t{1} << (index % 64))) != 0;
}

void mark_hook_pending(KnownElf *elf, int index) noexcept {
    elf->pending[index / 64] |= uint64_t{1} << (index % 64);
}

// maps 里这段映射是否是「我们要登记的目标 ELF」。判据与 LSPlt 自己的
// ScanHookInfo() 对齐（私有、可读、有路径、不是 [vdso] 这类伪映射），另外：
//   * 只看 offset == 0 的那段 —— LSPlt 也只在 offset 等于登记区间起点（0）的那段上
//     动手，其它段没有 ELF 头，找不出 .rel.plt；
//   * 排除框架自己的库，给自己打 GOT 补丁等于自己调自己；
//   * kPltScopeAll 为 false 时与 ByteHook 的 scope 保持一致，只碰应用/访客 so。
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

// 把 maps 里新出现的 ELF 收进 g_elves；同一个 inode 但映射起点变了（重新加载）时
// 清空该 ELF 的登记位图。调用方必须持有 g_mutex。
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
        if (g_elf_count >= kMaxKnownElves) {
            LOGW("hook lsplt: ELF table full (%d), %s will not be patched",
                 kMaxKnownElves, entry.path.c_str());
            return;
        }
        KnownElf &elf = g_elves[g_elf_count++];
        elf.dev = entry.dev;
        elf.inode = entry.inode;
        elf.start = entry.start;
    }
}

// 给新出现的 ELF 登记（hook × ELF）里所有还没登记过的组合，然后统一提交一次。
// 返回 false 表示 LSPlt 报提交失败 —— 它只给一个总体结论，不说是哪一条。没有新登记时
// 直接返回 true。
//
// 为什么用两个位图：LSPlt 的登记队列是一次性的，`DoHook(list&)` 处理完一条就把它从
// 队列里 erase，不管提交整体成没成功。所以「交给它了」和「确认改好了」必须分开记：
// 先写着 pending，CommitHook() 返回 true 才并进 registered；失败就丢 pending，下一次
// 加载重新登记一遍。重新登记是幂等的 —— `DoHook(addr)` 只在槽里的值不等于 callback 时
// 才写，而槽里的原值早在第一次提交时就进了 LSPlt 自己的 hooks 表。
bool commit_locked() noexcept {
    discover_elves_locked();

    for (int e = 0; e < g_elf_count; ++e) {
        KnownElf &elf = g_elves[e];
        memset(elf.pending, 0, sizeof(elf.pending));
        for (int h = 0; h < g_hook_count; ++h) {
            if (hook_registered_on(elf, h)) {
                continue;
            }
            // backup 传 nullptr：原始实现一律由调用方 dlsym 得到，不走 LSPlt 的回读。
            if (lsplt::RegisterHook(elf.dev, elf.inode, g_hooks[h].symbol,
                                    g_hooks[h].replacement, nullptr)) {
                mark_hook_pending(&elf, h);
            }
        }
    }

    bool requested = false;
    for (int e = 0; e < g_elf_count && !requested; ++e) {
        for (int h = 0; h < g_hook_count; ++h) {
            if (hook_pending_on(g_elves[e], h)) {
                requested = true;
                break;
            }
        }
    }
    if (!requested) {
        return true;
    }
    if (!lsplt::CommitHook()) {
        // LSPlt 只给一个总体结论，不说是哪一条失败。此时队列已经空了、注册位却没确认，
        // 只能整批丢掉 pending，等下一次加载重登记（重登记幂等，见上面的说明）。
        for (int e = 0; e < g_elf_count; ++e) {
            memset(g_elves[e].pending, 0, sizeof(g_elves[e].pending));
        }
        LOGW("hook lsplt: CommitHook reported a failure; will retry on the next load");
        return false;
    }
    // 提交成功：这一轮交出去的组合才算真的落到 GOT 上，并进 registered。
    for (int e = 0; e < g_elf_count; ++e) {
        for (int h = 0; h < g_hook_count; ++h) {
            if (hook_pending_on(g_elves[e], h)) {
                mark_hook_registered(&g_elves[e], h);
            }
        }
        memset(g_elves[e].pending, 0, sizeof(g_elves[e].pending));
    }
    return true;
}

// 找到同一 (symbol, replacement) 的位置，没有就新建。返回 -1 表示表满或参数非法。
int add_hook_locked(const HookInstall &request) noexcept {
    for (int i = 0; i < g_hook_count; ++i) {
        if (g_hooks[i].replacement == reinterpret_cast<void *>(request.replacement) &&
            strcmp(g_hooks[i].symbol, request.symbol) == 0) {
            return i;
        }
    }
    if (g_hook_count >= kMaxPendingHooks) {
        LOGE("hook lsplt: hook table full (%d), %s not installed", kMaxPendingHooks,
             request.symbol);
        return -1;
    }
    g_hooks[g_hook_count].symbol = request.symbol;
    g_hooks[g_hook_count].replacement = reinterpret_cast<void *>(request.replacement);
    return g_hook_count++;
}

// 新 so 加载完成的补登记。LSPlt 没有 dl-init 监视，之后才出现的 ELF 只能靠这里补上；
// 具体补哪些由 discover_elves_locked() 重新扫 maps 决定，path 只用来提前挡掉我们自己
// 的库，省掉一次全量 maps 扫描。
// 这个回调跑在 dlopen 返回点的调用方线程上，不能长时间阻塞，但一次 maps 扫描 + 一次
// 提交是毫秒级，可以接受。
void on_library_loaded(const char *path) noexcept {
    // 只按「是不是我们自己的库」过滤：kPltScopeAll 为 true 时系统库也要打，所以不能用
    // is_worth_scanning() 那套「只留应用 so」的判据。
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

bool lsplt_ready() noexcept {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_ready;
}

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
    // 登记进长期表即为成功，与 ByteHook 的「任务登记成功」同义：此刻未必有 ELF 用到这个
    // 符号（g_elves 里没有它，一个 GOT 都没改），之后加载的 so 由加载观察者补上。
    if (registered != nullptr) {
        *registered = true;
    }
    // 给已经加载的 ELF 立刻提交一次。结果不影响本次安装的结论：没改到任何槽时它就是
    // 一次空提交，失败也只是留待下一次加载重试。
    (void) commit_locked();

    // 原始实现由调用方 dlsym 得到（不读 LSPlt 的 backup）：它是该库导出的入口，比从
    // GOT 读旧值可靠 —— 旧值取决于链接器解析顺序，也可能已被别的框架改成代理函数。
    // 调用方在入口可能已被改写时会把 publish 置空（hook_backend.cpp 的 install_plt_leg），
    // 这里再兜一层：拿替换实现本身当原始实现发布，转发就直接跳回自己。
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
