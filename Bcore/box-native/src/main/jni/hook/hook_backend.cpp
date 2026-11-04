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

// 已经真正被 inline 腿改写过的函数入口。
// 为什么自己记：同一地址只能补一次，而「补过没有」不能从配置推断 —— 纯 PLT 配置
// 下 force_inline 点仍会用 Dobby 真的补上几个地址；反之 libc::Installer 的「同地址
// 别名」标记只表示别重复打补丁，纯 PLT 下那个地址其实一个字节都没被改过。
// 混淆的后果很实在：把「已补」误判成「没补」会对同一入口再下一次 inline（两条腿都
// 开时第二次必然失败或挂成代理链）；更致命的是「没补」被误判成「已补」的反面 ——
// 记录不可靠时 install() 认为入口没被改写，于是 PLT 腿把 dlsym 出来的入口当原始实现
// 发布出去，替换实现转发时又跳回自己，无限递归（0.8.9 启动即 SIGSEGV 的实测原因：
// io 一张表就 hook 了 ~100 个 libc 符号，旧实现只有 64 个槽，装满后新地址一律记不住，
// 而 crc 的 pread 与 pread64 在 bionic arm64 上是同一入口，于是被重复 inline 后又被
// PLT 腿发布了入口地址）。
//
// 结构：定长开地址哈希（不用 std::vector —— 安装路径在 noexcept 函数里，不能因分配
// 失败 terminate）。槽里存地址本身，nullptr 表示空槽；不删除，故「探测途中遇到空槽」
// 可以安全地判定键不存在。容量按实际安装点数量给：io ~100 + hide/ crc/ syscall 十余
// 个，负载不到 15%，探测基本一次命中。
constexpr size_t kInlinePatchCapacity = 1024;  // 必须是 2 的幂
// 单键探测上限。超过就认为这一条没能记住，把记录标记为不完整。
constexpr size_t kInlineProbeLimit = 64;

std::atomic<void *> g_inline_patched[kInlinePatchCapacity];
// 记录是否覆盖了所有「已生效的 inline 补丁」。false 之后不再变回 true（单调）：
// 一旦有地址没能记住，就再也无法区分「没补过」和「补过但忘了」，install() 必须按
// 保守（当作可能已改写）处理，见 install() 里的 entry_rewritten。
std::atomic<bool> g_inline_record_complete{true};

// 「PLT 腿不可用、已退回 inline」的日志只打一次。io 一张表就是 ~100 个符号，
// 逐条打会把真正有用的安装日志刷掉。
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
            // 空槽：插入总是抢占自己探测序列里的第一个空槽，且从不删除，故键一定
            // 不存在于更后面。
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
    // 当原始实现发布 —— 宁可让替换实现退回裸 syscall，也不能让转发跳回自己。
    if (g_inline_record_complete.exchange(false, std::memory_order_acq_rel)) {
        LOGW("hook inline: patch record exhausted its probe chain (%zu probes); "
             "later PLT hooks will not publish their original implementation",
             kInlineProbeLimit);
    }
}

// 记录是否可信。false 表示存在「补过但没记住」的地址，调用方必须按保守策略处理。
bool inline_record_complete() noexcept {
    return g_inline_record_complete.load(std::memory_order_acquire);
}

// 真正下一次 inline 补丁。framework 由调用方给：正常情况下是
// config::kInlineFramework；配置里没开 inline 时，force_inline 的安装点会指定
// kDobby（见 force_inline_framework()）。
//
// 注意：本函数**假定调用方已经持有 PatchGuard**（见 install()）：capture → 补丁 →
// restore 是一段不可分割的页权限操作，必须在调用方与 DobbyInstrument 串行化。这里
// 不能再拿锁，否则 install_mprotect_hook 那种外层已拿锁的调用点会死锁。
InlineOutcome install_inline(config::InlineFramework framework,
                            const HookInstall &request) noexcept {
    // ShadowHook 的 arm64 补丁（sh_inst_safe_rewrite）把被 hook 函数入口页
    // mprotect 成 PROT_READ|PROT_WRITE|PROT_EXEC 且从不还原，导致 /proc/self/maps
    // 里 libc 代码页变成「可写可执行」，被检测方报权限异常。Dobby 的
    // DobbyCodePatch 会自己恢复成 r-x，所以只需对 ShadowHook 这条腿做补丁前后
    // 的页权限记录 + 严格还原。
    //
    // 用 16 字节覆盖（arm64 上 ShadowHook 只写一条 4 字节相对跳转、Dobby 写
    // 12/16 字节），最多跨 2 页，容量给 2 足够。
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
            // 幂等：ShadowHook 只认第一次 init。即使 ByteHook 后端已先拉起它
            // （ByteHook 也需要 linker 监视），这里也不会失败。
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
        // 无论成败都还原：ShadowHook 在查重 / 失败路径也可能已经把入口页降过权。
        // restore_code_pages_strict 对不含 W 的普通代码段也 mprotect 回原权限
        // （restore_code_pages 只补含 W 的页，此处不适用）。
        box::syscall_hook::restore_code_pages_strict(pages, page_count);
    }

    // 只要入口已确认不是原始字节就记进表 —— 表里存的是「这个入口已被改写」，不是
    // 「这次是我们补的」。kAlreadyHooked / kHookedByOther 同样是已改写的地址，不记
    // 就会在下一次同样的安装里再试一遍（又一次 DUP / 又一次把入口当原始实现的风险）。
    if (entry_may_be_rewritten(outcome)) {
        mark_inline_patched(request.target);
    }
    return outcome;
}

// PLT 腿。入口已被 inline 补丁改写时不能发布原始实现：函数入口已经被改成跳到
// 替换实现，把 dlsym 出来的入口当「原始实现」调用会再次进入替换实现，无限递归。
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
        // 登记成功即视为拦截生效：GOT 改写真实发生，替换实现能进来。原始实现可能
        // 没拿到（target 未解析），此时业务侧 dispatch() 退回裸 syscall，语义仍可用。
        result->installed = true;
    }
}

// 真正下一次 inline 补丁（含 PatchGuard 与补丁记录）。PLT 腿不可用时的整表兜底
// 与 force_inline 点都走这里，两处语义一致：入口被改写后才算成功。
InlineOutcome apply_inline(config::InlineFramework framework,
                           const HookInstall &request) noexcept {
    if (framework == config::InlineFramework::kNone) {
        return InlineOutcome::kFailed;
    }
    if (was_inline_patched(request.target)) {
        // 记录里有这个地址：入口一定被改写过了。这不是失败，但不能算「本次补上」。
        return InlineOutcome::kAlreadyHooked;
    }
    // capture → 补丁 → restore 是一段不可分割的页权限操作：两个线程对同一页并发时，
    // 交错会导致页权限留在对方的中间态（见 install_inline 的注释）。锁只包 inline 腿
    // （唯一改写代码页权限的腿），PLT 腿不改页，无需串行。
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
        // 这里不是错误：execve / mprotect / dl_iterate_phdr 会用 force_inline 把
        // Dobby 拉起来，正是设计上的保底。打出来是为了让人在日志里看到
        // libdobby.so 出现的原因。
        LOGI("hook backend: no inline leg configured; force_inline installs will "
             "use %s",
             force_inline_backend_name());
    } else if constexpr (!uses_plt_hook()) {
        LOGI("hook backend: no PLT leg configured; every symbol goes through "
             "inline (%s)",
             inline_backend_name());
    } else {
        // 两条腿都配了，但**不是**每个符号都装两条：普通符号只走 PLT，inline 只用于
        // force_inline 点与 PLT 不可用时的整表兜底。日志写清楚，免得看到
        // "shadowhook+bytehook" 就以为 io 那 ~100 个符号都被改了代码页。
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
        // 两条腿都靠 dlsym 地址工作。PLT 腿理论上只靠符号名也能改 GOT，但那样发布
        // 不出原始实现，替换函数没有可转发目标，装上也只会把调用打断。
        LOGE("hook %s: symbol not found", request.symbol);
        return result;
    }

    // inline 腿用哪个框架：正常是配置里的；force_inline 且没开 inline 时退回 Dobby。
    // 这几个强制点（execve / mprotect / __loader_dl_iterate_phdr）的正确性依赖
    // 「进程级生效」，静默跳过会让路径翻译和反检测悄悄失效，比多载入一份 Dobby 更糟。
    const config::InlineFramework inline_framework =
        request.force_inline ? force_inline_framework()
                             : config::kInlineFramework;

    // 这个地址的 inline 补丁是否真的已生效 —— 只认本模块记录。不能用「调用方说这是
    // 别名」推断：别名只说明两符号指向同一入口，不代表上次安装成功。
    const bool already_patched = was_inline_patched(request.target);
    // 记录本身是否可信。false（探测链用尽过）时「不在表里」既可能是没补过，也可能是
    // 补过但忘了记 —— 后一种情况下把 dlsym 入口当原始实现发布出去就是无限递归。
    const bool record_complete = inline_record_complete();

    // 1) force_inline 点：只走 inline、不装 PLT。
    //
    // 不装 PLT 有两个原因：这类点要求进程级生效（PLT 的部分覆盖没有意义），且调用方
    // 往往「inline 失败就做别的保底」（例如 phdr_hider 改用 __loader_ 地址）；PLT 只
    // 登记一个长期任务就报「已安装」，会把保底路径挡掉。
    //
    // 凡是「入口已可能被改写」的情形都算成功：拦截确实在生效，调用方不需要再走保底。
    // kAlreadyHooked 也算「inline 腿在该地址上生效」（进入已是跳转，可能是别名符号
    // 先装的），与下面第 3) 步的判定保持一致。
    if (request.force_inline) {
        const InlineOutcome outcome = apply_inline(inline_framework, request);
        result.inline_installed =
            outcome == InlineOutcome::kInstalled ||
            outcome == InlineOutcome::kAlreadyHooked;
        result.installed = entry_may_be_rewritten(outcome);
        return result;
    }

    // 2) 普通符号：PLT 优先。
    //
    // 只要配置了 PLT 腿就只装 PLT，不叠加 inline —— io 一张表 ~100 个符号，全量
    // inline 会逐段改写 libc 代码页并吃掉 ShadowHook 的 island 池（每个 ELF 约 256
    // 个点），而 PLT 已经覆盖「访客 so 经 GOT 调用」这一绝大多数场景。需要进程级
    // 生效的漏网点由调用方自己标 force_inline（见 io_install.cpp 的 getdents64 /
    // execve）。
    //
    // 入口已被 inline 改写时不能把 dlsym 地址当原始实现发布（会无限递归）。现在
    // inline 只作用于 force_inline 的个位数地址，故精确命中补丁记录 + 「记录本身
    // 不可信」两者都要算：后者意味着这个地址可能被改写却没记下来，无从区分。
    const bool entry_rewritten =
        already_patched ||
        (inline_framework != config::InlineFramework::kNone && !record_complete);
    if (uses_plt_hook()) {
        install_plt(request, entry_rewritten, &result);
        if (result.plt_registered) {
            return result;
        }
        // 登记失败（ByteHook 初始化失败 / 模式冲突 / 任务被丢弃）才继续往下走：
        // 整张表退回 inline，避免「PLT 没起来 → 全部 hook 静默失效」。只在第一条
        // 上打日志：io 一张表就有 ~100 个符号，逐条打会把日志刷掉。
        bool expected = false;
        if (g_plt_fallback_logged.compare_exchange_strong(expected, true,
                                                          std::memory_order_acq_rel)) {
            LOGW("hook: PLT leg unavailable; falling back to the inline leg (%s). "
                 "Further installs take the same path silently",
                 inline_backend_name());
        }
    }

    // 3) PLT 腿没配或没起来：退回 inline。
    //
    // 走到这里说明 PLT 一个 GOT 都没改成（任务没登记成功），入口仍是原始字节，所以
    // inline 成功后由它独占发布原始实现（trampoline）。这也是为什么「PLT 优先」不会
    // 碰上「PLT 先发布了入口地址、inline 再装」的递归风险：两条腿永远不会在同一次
    // 安装里都落地。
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
