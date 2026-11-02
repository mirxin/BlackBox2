#include "hook_backend.h"

#include <atomic>

#include "hook/bytehook/bytehook_backend.h"
#include "hook/dobby/dobby_backend.h"
#include "hook/shadowhook/shadowhook_backend.h"
#include "log.h"

namespace box::hook {
namespace {

// 已经真正被 inline 腿改写过的函数入口。
//
// 为什么需要自己记：inline 补丁改的是函数入口，同一地址只能补一次，而「补过
// 没有」不能从配置推断 ——
//   * 纯 PLT 配置下，force_inline 的安装点仍会用 Dobby 真的补上几个地址；
//   * 反过来，libc::Installer 的「同地址别名」标记只表示**别重复打补丁**，在纯
//     PLT 配置下那个地址其实一个字节都没被改过。
//
// 两者混淆的后果很实在：把「被补过」的地址误判成没补，会对同一入口再下一次
// inline（必然失败）；把没补过的误判成补过，就会把 dlsym 得到的入口当原始实现
// 发布出去 —— 替换实现转发时又跳回自己，无限递归。
//
// 容量：force_inline 的安装点是个位数量级（execve / mprotect /
// __loader_dl_iterate_phdr + 少数 libc 符号），64 条绰绰有余。用固定数组而不是
// std::vector：安装路径在 noexcept 函数里，不能因为 push_back 分配失败而
// std::terminate。记满之后退化为「不再记录」，最坏结果只是重复尝试一次补丁。
constexpr size_t kInlinePatchCapacity = 64;
std::atomic<size_t> g_inline_patch_reserved{0};

// 每个槽位自己的就绪标志。不能只用「已用数量」一个计数器：那样必须先写槽位再
// 前移计数，而多个线程并发安装不同地址时无法原子地同时做到这两件事 ——
// 计数先动，后来者会读到还没写进去的槽（读到 nullptr，只是漏判）；
// 计数后动，又会漏记已经写好的地址。逐槽标志把「写了」和「算数」合成一次
// release 存储，读者用 acquire 读，顺序是确定的。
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
    // fetch_add 抢一个独占槽位：CAS 循环也能做，但这里只关心「不要两个人写同
    // 一个槽」，fetch_add 就够了，而且不会被 ABA 干扰。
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
bool install_inline(config::InlineFramework framework,
                    const HookInstall &request) noexcept {
    bool installed = false;
    switch (framework) {
        case config::InlineFramework::kDobby:
            installed = dobby_install(request);
            break;
        case config::InlineFramework::kShadowhook:
            // 幂等：ShadowHook 只认第一次 init，之后直接返回那次的结果。因此
            // 即使 ByteHook 后端已经先把它拉起来（它也需要 ShadowHook 的
            // linker 监视），这里也不会失败。
            installed = shadowhook_prepare() && shadowhook_install(request);
            break;
        case config::InlineFramework::kNone:
            break;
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
        // 登记成功即视为拦截生效：GOT 改写是真实发生的，替换实现能进来。
        // 原始实现可能没拿到（target 未解析），此时业务侧的 dispatch() 会
        // 退回裸 syscall，语义上仍然可用（见 io/hook_call.h）。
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
        // 两条腿都靠 dlsym 出来的地址工作。PLT 腿理论上只靠符号名也能改 GOT，
        // 但那样发布不出原始实现，业务侧的替换函数没有可转发的目标，装上也只会
        // 把调用打断。
        LOGE("hook %s: symbol not found", request.symbol);
        return result;
    }

    // inline 腿用哪个框架：
    //   * 正常情况：配置里的那个；
    //   * force_inline 且配置里没开 inline：退回 Dobby（force_inline_framework()）。
    //     这几个强制安装点（execve / mprotect / __loader_dl_iterate_phdr）的正确性
    //     依赖「进程级生效」，静默跳过会让路径翻译和反检测悄悄失效，比多载入一份
    //     Dobby 更糟。拆分前的实现就是这个语义（want_inline = force_inline || 配置）。
    const config::InlineFramework inline_framework =
        request.force_inline ? force_inline_framework()
                             : config::kInlineFramework;

    // 这个地址上的 inline 补丁是否真的已经生效 —— 只认本模块的记录。
    // 不能用「调用方说这是别名」来推断：别名只说明两个符号指向同一入口，不代表
    // 上一次安装成功了；纯 PLT 配置下更是从来没补过。
    const bool already_patched = was_inline_patched(request.target);

    // 1) inline 腿。
    //
    // 已经补过的地址跳过（同一入口不能再补一次）；没补过就补，不管调用方怎么
    // 说 —— 上一次可能失败了，重试才对。
    //
    // force_inline 的安装点靠返回值决定是否启用保底路径，所以已经补过的地址直接
    // 报成功。
    if (inline_framework != config::InlineFramework::kNone && !already_patched) {
        result.inline_installed = install_inline(inline_framework, request);
        result.installed = result.inline_installed;
    } else if (request.force_inline && already_patched) {
        result.installed = true;
        result.inline_installed = true;
        return result;
    }

    // 2) PLT 腿。
    //
    // force_inline 的安装点**不装** PLT：这类点要求进程级生效，而且往往
    // 「inline 失败就去做别的保底处理」（例如 phdr_hider 会改用 __loader_ 的
    // 地址）。PLT 腿的部分覆盖会让 install() 报「已安装」，把保底路径挡掉。
    //
    // 其余情况只要配了 PLT 腿就装：即使这个符号是某次安装的别名、入口已经被
    // 别的名字补过，别名对应的仍是**另一个 GOT 槽**，不补就漏。
    //
    // 入口真的被改写过时不能把 dlsym 出来的地址当原始实现发布（会无限递归）。
    const bool entry_rewritten = result.inline_installed || already_patched;
    if (uses_plt_hook() && !request.force_inline) {
        install_plt(request, entry_rewritten, &result);
    }

    return result;
}

}  // namespace box::hook
