#include "hook_backend.h"

#include <atomic>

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
// 混淆的后果很实在：把「已补」误判成「没补」会对同一入口再下一次 inline（必失败）；
// 把「没补」误判成「已补」会把 dlsym 入口当原始实现发布出去 —— 转发时又跳回自己，
// 无限递归。
// 容量：force_inline 点是个位数，64 条足够。用固定数组而非 std::vector：安装路径在
// noexcept 函数里，不能因 push_back 分配失败而 terminate。记满退化为「不再记录」，
// 最坏只是重复尝试一次补丁。
constexpr size_t kInlinePatchCapacity = 64;
std::atomic<size_t> g_inline_patch_reserved{0};

// 每个槽位自己的就绪标志。不能只用「已用数量」一个计数器：多线程并发安装不同地址
// 时无法原子地「先写槽位再前移计数」。逐槽标志把「写了」和「算数」合成一次 release
// 存储，读者用 acquire 读，顺序确定。
struct InlinePatchSlot {
    std::atomic<bool> ready{false};
    void *address = nullptr;  // 只在 ready 发布前写，之后只读
};
InlinePatchSlot g_inline_patched[kInlinePatchCapacity];

bool was_inline_patched(const void *target) noexcept {
    const size_t reserved =
        g_inline_patch_reserved.load(std::memory_order_acquire);
    const size_t count =
        reserved < kInlinePatchCapacity ? reserved : kInlinePatchCapacity;
    for (size_t i = 0; i < count; ++i) {
        if (g_inline_patched[i].ready.load(std::memory_order_acquire) &&
            g_inline_patched[i].address == target) {
            return true;
        }
    }
    return false;
}

void mark_inline_patched(void *target) noexcept {
    if (was_inline_patched(target)) {
        return;
    }
    // fetch_add 抢一个独占槽位：只关心「不要两个人写同一个槽」，CAS 循环也能做但
    // 没有额外收益。
    const size_t index = g_inline_patch_reserved.fetch_add(
        1, std::memory_order_acq_rel);
    if (index >= kInlinePatchCapacity) {
        LOGW("hook inline: patch record is full (%zu entries); further addresses "
             "will be patched without being remembered",
             kInlinePatchCapacity);
        return;
    }
    g_inline_patched[index].address = target;
    // release：地址必须先于 ready 可见。
    g_inline_patched[index].ready.store(true, std::memory_order_release);
}

// 真正下一次 inline 补丁。framework 由调用方给：正常情况下是
// config::kInlineFramework；配置里没开 inline 时，force_inline 的安装点会指定
// kDobby（见 force_inline_framework()）。
//
// 注意：本函数**假定调用方已经持有 PatchGuard**（见 install()）：capture → 补丁 →
// restore 是一段不可分割的页权限操作，必须在调用方与 DobbyInstrument 串行化。这里
// 不能再拿锁，否则 install_mprotect_hook 那种外层已拿锁的调用点会死锁。
bool install_inline(config::InlineFramework framework,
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

    bool installed = false;
    switch (framework) {
        case config::InlineFramework::kDobby:
            installed = dobby_install(request);
            break;
        case config::InlineFramework::kShadowhook:
            // 幂等：ShadowHook 只认第一次 init。即使 ByteHook 后端已先拉起它
            // （ByteHook 也需要 linker 监视），这里也不会失败。
            installed = shadowhook_prepare() && shadowhook_install(request);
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

    if (installed) {
        mark_inline_patched(request.target);
    }
    return installed;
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
    // 别名」推断：别名只说明两符号指向同一入口，不代表上次安装成功；纯 PLT 配置下
    // 更是从来没补过。
    const bool already_patched = was_inline_patched(request.target);

    // 1) inline 腿。已经补过的地址跳过（同一入口不能再补）；没补过就补，不管调用方
    // 怎么说 —— 上次可能失败了，重试才对。force_inline 点靠返回值决定保底路径，所以
    // 已补过的地址直接报成功。
    if (inline_framework != config::InlineFramework::kNone && !already_patched) {
        // capture → 补丁 → restore 是一段不可分割的页权限操作：两个线程对同一页并发
        // 时，交错会导致页权限留在对方的中间态（见 install_inline 的注释）。锁只包
        // inline 腿（唯一改写代码页权限的腿），PLT 腿不改页，无需串行。
        box::syscall_hook::PatchGuard guard;
        result.inline_installed = install_inline(inline_framework, request);
        result.installed = result.inline_installed;
    } else if (request.force_inline && already_patched) {
        result.installed = true;
        result.inline_installed = true;
        return result;
    }

    // 2) PLT 腿。force_inline 点**不装** PLT：这类点要求进程级生效，且往往「inline
    // 失败就做别的保底」（例如 phdr_hider 改用 __loader_ 地址）。PLT 的部分覆盖会
    // 让 install() 报「已安装」，挡掉保底路径。其余情况只要配了 PLT 就装：即使该
    // 符号是别名、入口已补过，别名仍对应另一 GOT 槽，不补就漏。入口真被改写过时
    // 不能把 dlsym 地址当原始实现发布（会无限递归）。
    const bool entry_rewritten = result.inline_installed || already_patched;
    if (uses_plt_hook() && !request.force_inline) {
        install_plt(request, entry_rewritten, &result);
    }

    return result;
}

}  // namespace box::hook
