#include "hook_backend.h"

#include <atomic>
#include <cstdint>

#include "hook/bytehook/bytehook_backend.h"
#include "hook/dobby/dobby_backend.h"
#include "hook/shadowhook/shadowhook_backend.h"
#include "log.h"
#include "syscall/syscall_scan.h"

namespace box::hook {
namespace {

// 已经被 inline 腿改写过的函数入口。必须自己记：同一地址只能补一次，而「补过没有」
// 不能从配置推断——纯 PLT 配置下 force_inline 点仍会用 Dobby 真补几个地址；反过来
// libc::Installer 的「同地址别名」标记只表示别重复打补丁，纯 PLT 下那个地址一个字节
// 都没改过。把「没补」当「已补」最致命：install() 以为入口没被改写，于是 PLT 腿把
// dlsym 出的入口当原始实现发布，替换实现转发时跳回自己，无限递归（0.8.9 启动即
// SIGSEGV：io 表 hook 了 ~100 个符号，旧实现只有 64 个槽，装满后新地址记不住，而 crc
// 的 pread 与 pread64 在 bionic arm64 上是同一入口）。
//
// 结构：定长开地址哈希（不用 std::vector——安装路径在 noexcept 函数里，不能因分配
// 失败 terminate）。槽里存地址，nullptr 表示空槽；从不删除，故探测遇空槽即键不存在。
constexpr size_t kInlinePatchCapacity = 1024;  // 必须是 2 的幂
// 单键探测上限。超过就认为这一条没能记住，把记录标记为不完整。
constexpr size_t kInlineProbeLimit = 64;

std::atomic<void *> g_inline_patched[kInlinePatchCapacity];
// 记录是否覆盖所有「已生效的 inline 补丁」。false 后不再变回 true（单调）：一旦有
// 地址没记住，就无法区分「没补过」和「补过但忘了」，install() 必须按保守处理。
std::atomic<bool> g_inline_record_complete{true};

// 「PLT 腿不可用、已退回 inline」的日志只打一次，否则 ~100 条会刷掉有用的日志。
std::atomic<bool> g_plt_fallback_logged{false};

size_t inline_slot_index(const void *target) noexcept {
    // 目标都是函数入口，至少 4 字节对齐，先右移掉必然为 0 的低位再混合。
    uintptr_t value = reinterpret_cast<uintptr_t>(target) >> 2;
    value ^= value >> 17;
    value *= 0x9e3779b97f4a7c15ULL;  // 64 位黄金比例，打散高位
    return static_cast<size_t>(value >> 40) & (kInlinePatchCapacity - 1);
}

bool was_inline_patched(const void *target) noexcept {
    const size_t base = inline_slot_index(target);
    for (size_t probe = 0; probe < kInlineProbeLimit; ++probe) {
        const size_t index = (base + probe) & (kInlinePatchCapacity - 1);
        void *value = g_inline_patched[index].load(std::memory_order_acquire);
        if (value == target) {
            return true;
        }
        if (value == nullptr) {
            // 空槽：插入总是抢占自己探测序列里的第一个空槽，且从不删除。
            return false;
        }
    }
    return false;
}

void mark_inline_patched(void *target) noexcept {
    if (was_inline_patched(target)) {
        return;
    }
    const size_t base = inline_slot_index(target);
    for (size_t probe = 0; probe < kInlineProbeLimit; ++probe) {
        const size_t index = (base + probe) & (kInlinePatchCapacity - 1);
        void *expected = nullptr;
        if (g_inline_patched[index].compare_exchange_strong(
                expected, target, std::memory_order_acq_rel)) {
            return;
        }
        if (expected == target) {
            return;  // 并发安装同一地址，别的线程刚插进去
        }
    }
    // 探测链用尽：这条没能记住。降级到「记录不可信」，让 install() 不再把入口地址
    // 当原始实现发布——宁可退回裸 syscall，也不能让转发跳回自己。
    if (g_inline_record_complete.exchange(false, std::memory_order_acq_rel)) {
        LOGW("hook inline: patch record exhausted its probe chain (%zu probes); "
             "later PLT hooks will not publish their original implementation",
             kInlineProbeLimit);
    }
}

// 记录是否可信。false 表示存在「补过但没记住」的地址，调用方按保守策略处理。
bool inline_record_complete() noexcept {
    return g_inline_record_complete.load(std::memory_order_acquire);
}

// 真正下一次 inline 补丁。framework 正常是 config::kInlineFramework；配置没开 inline
// 时，force_inline 的安装点会指定 kDobby（见 force_inline_framework()）。
//
// 本函数假定调用方已持有 PatchGuard（见 install()）：capture → 补丁 → restore 是不可
// 分割的页权限操作。这里不能再拿锁，否则外层已拿锁的调用点（install_mprotect_hook）
// 会死锁。
InlineOutcome install_inline(config::InlineFramework framework,
                            const HookInstall &request) noexcept {
    // ShadowHook 的 arm64 补丁（sh_inst_safe_rewrite）把入口页 mprotect 成 rwx 且
    // 从不还原，/proc/self/maps 里 libc 代码页就变成可写可执行，被检测方报权限异常。
    // Dobby 的 DobbyCodePatch 自己会恢复成 r-x，所以只需对 ShadowHook 这条腿做补丁
    // 前后的页权限记录 + 严格还原。按 16 字节覆盖（ShadowHook 只写 4 字节，Dobby 写
    // 12/16 字节），最多跨 2 页。
    box::syscall_hook::CodePageProtection pages[2] = {};
    size_t page_count = 0;
    if (framework == config::InlineFramework::kShadowhook) {
        page_count = box::syscall_hook::capture_code_pages(
            reinterpret_cast<uintptr_t>(request.target), 16, pages, 2);
    }

    InlineOutcome outcome = InlineOutcome::kFailed;
    switch (framework) {
        case config::InlineFramework::kDobby:
            outcome = dobby_install(request);
            break;
        case config::InlineFramework::kShadowhook:
            // 幂等：ShadowHook 只认第一次 init，ByteHook 后端可能已先拉起它。
            if (shadowhook_prepare()) {
                outcome = shadowhook_install(request);
            } else {
                outcome = InlineOutcome::kFailed;
            }
            break;
        case config::InlineFramework::kNone:
            break;
    }

    if (framework == config::InlineFramework::kShadowhook && page_count != 0) {
        // 无论成败都还原：ShadowHook 在查重/失败路径也可能已把入口页降过权。
        // restore_code_pages_strict 对不含 W 的普通代码段也 mprotect 回原权限。
        box::syscall_hook::restore_code_pages_strict(pages, page_count);
    }

    // 只要入口已确认不是原始字节就记进表——表里存的是「这个入口已被改写」，不是
    // 「这次是我们补的」。kAlreadyHooked / kHookedByOther 同样是已改写的地址。
    if (entry_may_be_rewritten(outcome)) {
        mark_inline_patched(request.target);
    }
    return outcome;
}

// PLT 腿。入口已被 inline 改写时不能发布原始实现：入口已跳到替换实现，再把 dlsym
// 出的入口当原始实现调用会再次进入替换实现，无限递归。
void install_plt(const HookInstall &request, bool entry_rewritten,
                 InstallResult *result) noexcept {
    HookInstall plt_request = request;
    if (entry_rewritten) {
        plt_request.publish = nullptr;
    }

    bool registered = false;
    result->plt_patched = bytehook_install(plt_request, &registered);
    result->plt_registered = registered;
    if (registered) {
        // 登记成功即视为拦截生效：GOT 改写真实发生。原始实现可能没拿到（target 未
        // 解析），此时 dispatch() 退回裸 syscall，语义仍可用。
        result->installed = true;
    }
}

// 真正下一次 inline 补丁（含 PatchGuard 与补丁记录）。PLT 腿不可用时的整表兜底与
// force_inline 点都走这里：入口被改写才算成功。
InlineOutcome apply_inline(config::InlineFramework framework,
                           const HookInstall &request) noexcept {
    if (framework == config::InlineFramework::kNone) {
        return InlineOutcome::kFailed;
    }
    if (was_inline_patched(request.target)) {
        // 记录里有这个地址：入口一定被改写过了。不是失败，但不能算「本次补上」。
        return InlineOutcome::kAlreadyHooked;
    }
    // 锁只包 inline 腿（唯一改写代码页权限的腿），PLT 腿不改页，无需串行。
    box::syscall_hook::PatchGuard guard;
    return install_inline(framework, request);
}

}  // namespace

const char *backend_name() noexcept {
    // 返回只读段里的字面量，不需要加锁。
    if constexpr (config::kInlineFramework ==
                      config::InlineFramework::kDobby &&
                  config::kPltFramework == config::PltFramework::kBytehook) {
        return "dobby+bytehook";
    } else if constexpr (config::kInlineFramework ==
                             config::InlineFramework::kDobby &&
                         config::kPltFramework ==
                             config::PltFramework::kNone) {
        return "dobby";
    } else if constexpr (config::kInlineFramework ==
                             config::InlineFramework::kShadowhook &&
                         config::kPltFramework ==
                             config::PltFramework::kBytehook) {
        return "shadowhook+bytehook";
    } else if constexpr (config::kInlineFramework ==
                             config::InlineFramework::kShadowhook &&
                         config::kPltFramework ==
                             config::PltFramework::kNone) {
        return "shadowhook";
    } else if constexpr (config::kPltFramework ==
                         config::PltFramework::kBytehook) {
        return "bytehook";
    } else {
        return "none";
    }
}

void log_backend_config() noexcept {
    LOGI("hook backend: %s (inline=%s, plt=%s, plt-scope=%s)", backend_name(),
         inline_backend_name(), plt_backend_name(),
         plt_scope_all() ? "all-elfs" : "guest-so");
    if (!uses_inline_hook() && !uses_plt_hook()) {
        LOGW("hook backend: both legs are disabled; only force_inline installs "
             "(%s) will be applied",
             force_inline_backend_name());
    } else if constexpr (!uses_inline_hook()) {
        // 不是错误：execve / mprotect / dl_iterate_phdr 会用 force_inline 把 Dobby
        // 拉起来，正是设计上的保底。打出来是为了在日志里看到 libdobby.so 的来由。
        LOGI("hook backend: no inline leg configured; force_inline installs will "
             "use %s",
             force_inline_backend_name());
    } else if constexpr (!uses_plt_hook()) {
        LOGI("hook backend: no PLT leg configured; every symbol goes through "
             "inline (%s)",
             inline_backend_name());
    } else {
        LOGI("hook backend: PLT is the primary leg (%s), inline (%s) is used only "
             "for force_inline points and as a table-wide fallback",
             plt_backend_name(), inline_backend_name());
    }
}

bool prepare() noexcept {
    // inline 腿里只有 ShadowHook 需要进程级初始化；Dobby 是每次安装时按需做的。
    if constexpr (config::kInlineFramework ==
                  config::InlineFramework::kShadowhook) {
        if (!shadowhook_prepare()) {
            LOGE("hook backend: shadowhook (inline) is unavailable");
        }
    }

    if constexpr (config::kPltFramework != config::PltFramework::kNone) {
        return bytehook_prepare();
    }
    return true;
}

InstallResult install(const HookInstall &request) noexcept {
    InstallResult result;
    if (request.replacement == nullptr || request.symbol == nullptr) {
        LOGE("hook: invalid request (symbol=%s)",
             request.symbol != nullptr ? request.symbol : "?");
        return result;
    }
    if (request.target == nullptr) {
        // 两条腿都靠 dlsym 地址工作。只靠符号名改 GOT 发布不出原始实现，替换函数没有
        // 可转发目标，装了只会把调用打断。
        LOGE("hook %s: symbol not found", request.symbol);
        return result;
    }

    const config::InlineFramework inline_framework =
        request.force_inline ? force_inline_framework()
                             : config::kInlineFramework;

    // 这个地址的 inline 补丁是否真已生效——只认本模块记录。不能用「调用方说这是
    // 别名」推断：别名只说明两符号指向同一入口，不代表上次安装成功。
    const bool already_patched = was_inline_patched(request.target);
    // 记录不可信时「不在表里」既可能没补过、也可能补过但忘了记——后一种情况下把
    // dlsym 入口当原始实现发布就是无限递归。
    const bool record_complete = inline_record_complete();

    // 1) force_inline 点：只走 inline、不装 PLT。
    //
    // 不装 PLT 有两个原因：这类点要求进程级生效（PLT 的部分覆盖没有意义），且调用方
    // 往往「inline 失败就做别的保底」（如 phdr_hider 改用 __loader_ 地址），而 PLT 只
    // 登记一个长期任务就报「已安装」，会把保底路径挡掉。凡是「入口已可能被改写」的
    // 情形都算成功，调用方不需要再走保底。
    if (request.force_inline) {
        const InlineOutcome outcome = apply_inline(inline_framework, request);
        result.inline_installed =
            outcome == InlineOutcome::kInstalled ||
            outcome == InlineOutcome::kAlreadyHooked;
        result.installed = entry_may_be_rewritten(outcome);
        return result;
    }

    // 2) 普通符号：PLT 优先，不叠加 inline——全量 inline 会改写 libc 代码页并耗尽
    // ShadowHook 的 island 池，而 PLT 已覆盖「访客 so 经 GOT 调用」这一绝大多数场景。
    // 入口已被改写时不能把 dlsym 地址当原始实现发布（会无限递归）：inline 只作用于
    // force_inline 的个位数地址，故精确命中补丁记录与「记录不可信」都要算。
    const bool entry_rewritten =
        already_patched ||
        (inline_framework != config::InlineFramework::kNone && !record_complete);
    if (uses_plt_hook()) {
        install_plt(request, entry_rewritten, &result);
        if (result.plt_registered) {
            return result;
        }
        // 登记失败（init 失败/模式冲突/任务被丢弃）才继续：整张表退回 inline。只在
        // 第一条上打日志，否则 ~100 条会刷掉日志。
        bool expected = false;
        if (g_plt_fallback_logged.compare_exchange_strong(expected, true,
                                                          std::memory_order_acq_rel)) {
            LOGW("hook: PLT leg unavailable; falling back to the inline leg (%s). "
                 "Further installs take the same path silently",
                 inline_backend_name());
        }
    }

    // 3) PLT 腿没配或没起来：退回 inline。走到这里说明 PLT 一个 GOT 都没改成，入口仍是
    // 原始字节，inline 成功后由它独占发布原始实现（trampoline）。所以两条腿永远不会
    // 在同一次安装里都落地。
    if (inline_framework != config::InlineFramework::kNone) {
        const InlineOutcome outcome = apply_inline(inline_framework, request);
        result.inline_installed =
            outcome == InlineOutcome::kInstalled ||
            outcome == InlineOutcome::kAlreadyHooked;
        result.installed = result.inline_installed;
    }

    return result;
}

}  // namespace box::hook
