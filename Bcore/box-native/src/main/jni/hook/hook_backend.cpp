#include "hook_backend.h"

#include "hook/bytehook/bytehook_backend.h"
#include "hook/dobby/dobby_backend.h"
#include "log.h"

namespace box::hook {

const char *backend_name() noexcept {
    switch (backend()) {
        case Backend::kDobby:
            return "dobby";
        case Backend::kBytehook:
            return "bytehook";
        case Backend::kBoth:
            return "both";
    }
    return "unknown";
}

void log_backend_config() noexcept {
    LOGI("hook backend: %s (inline=%s, plt=%s, plt-scope=%s)", backend_name(),
         uses_inline_hook() ? "on" : "off", uses_plt_hook() ? "on" : "off",
         plt_scope_all() ? "all-elfs" : "guest-so");
}

bool prepare() noexcept {
    if (!uses_plt_hook()) {
        return true;
    }
    // ShadowHook / ByteHook 都是 constexpr 关不掉的：两个库无条件链接，这条腿
    // 是否真的下 hook 由 bytehook_install() 的调用点决定。
    return bytehook_prepare();
}

InstallResult install(const HookInstall &request) noexcept {
    InstallResult result;
    if (request.replacement == nullptr || request.symbol == nullptr) {
        LOGE("hook: invalid request (symbol=%s)",
             request.symbol != nullptr ? request.symbol : "?");
        return result;
    }

    // inline 腿。两种情况要走它：
    //   1. 通用安装器（libc 批量表）且当前配置包含 inline；
    //   2. 调用方强制要求（force_inline）：这类安装点必须进程级生效，或者根本
    //      没有可改的 GOT 槽，PLT 腿帮不上忙。
    const bool want_inline = request.force_inline || uses_inline_hook();
    if (want_inline && !request.inline_already_installed) {
        result.inline_installed = dobby_install(request);
        result.installed = result.inline_installed;
    }

    if (uses_plt_hook()) {
        // PLT 腿要不要发布原始实现？
        //
        //   * 只有 PLT 腿时：发布调用方 dlsym 出来的地址。它就是这个库导出的
        //     入口，比从 GOT 里读旧值可靠（旧值取决于链接器解析顺序，而且可能
        //     已经被别的框架改过）。
        //   * 两条腿都装、且 inline 腿成功时：**不能**发布 —— 函数入口已经被
        //     inline 腿改成跳到替换实现，把那个地址当「原始实现」调用会再次
        //     进入替换实现，无限递归。此时原始实现只由 inline 的 trampoline
        //     提供。
        HookInstall plt_request = request;
        if (result.inline_installed) {
            plt_request.publish = nullptr;
        }

        bool registered = false;
        result.plt_patched = bytehook_install(plt_request, &registered);
        result.plt_registered = registered;
        if (registered) {
            // 登记成功即视为拦截生效：GOT 改写是真实发生的，替换实现能进来。
            // 原始实现可能没拿到（target 未解析），此时业务侧的 dispatch() 会
            // 退回裸 syscall，语义上仍然可用（见 io/hook_call.h）。
            result.installed = true;
        }
    }

    return result;
}

}  // namespace box::hook
