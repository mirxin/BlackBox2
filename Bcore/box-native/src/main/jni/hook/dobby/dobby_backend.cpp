#include "dobby_backend.h"

#include <dlfcn.h>

#include "log.h"

namespace box::hook {

bool has_room_for_patch(const void *target, size_t patch_size) {
    Dl_info self{};
    if (dladdr(target, &self) == 0 || self.dli_saddr == nullptr) {
        return false;
    }
    if (self.dli_saddr != target) {
        return false;  // 不是符号起点，保守放弃
    }

    Dl_info last{};
    const char *last_byte = static_cast<const char *>(target) + patch_size - 1;
    if (dladdr(last_byte, &last) == 0 || last.dli_saddr == nullptr) {
        return false;
    }
    // 补丁最后一个字节仍落在同一符号内才算不越界。
    return last.dli_saddr == self.dli_saddr;
}

InlineOutcome dobby_install(const HookInstall &request) noexcept {
    if (request.target == nullptr) {
        LOGE("hook %s: symbol not found", request.symbol);
        return InlineOutcome::kFailed;
    }
    if (request.replacement == nullptr) {
        LOGE("hook %s: null replacement", request.symbol);
        return InlineOutcome::kFailed;
    }

    const size_t patch_size = trampoline_patch_size(
        request.target, reinterpret_cast<const void *>(request.replacement));
    if (!has_room_for_patch(request.target, patch_size)) {
        LOGW("skip %s: function too small for a %zu-byte patch (would clobber neighbour)",
             request.symbol, patch_size);
        return InlineOutcome::kFailed;
    }

    dobby_dummy_func_t original = nullptr;
    const int ret = DobbyHook(request.target, request.replacement, &original);
    if (ret != 0) {
        // 同一地址重复 DobbyHook 是这里最常见的失败。究竟是「入口本来就装着我们的
        // 补丁」还是「这条请求本身有问题」，只有分发器手里的补丁记录能回答，所以这里
        // 一律报 kFailed，由 install() 结合 was_inline_patched() 再定性。
        LOGW("hook %s failed: %d", request.symbol, ret);
        return InlineOutcome::kFailed;
    }
    if (original == nullptr) {
        // 没有 trampoline 就无法安全回退，撤销补丁让函数恢复原状。
        LOGW("hook %s installed without trampoline; rolling back", request.symbol);
        DobbyDestroy(request.target);
        return InlineOutcome::kFailed;
    }
    if (original == request.target) {
        // Dobby 把入口本身回填成 original：这不是 trampoline，入口已经被改写，
        // 转发就是跳回自己。撤销并明确告知调用方入口已不可信。
        LOGW("hook %s: returned the entry itself as original; rolling back",
             request.symbol);
        DobbyDestroy(request.target);
        return InlineOutcome::kHookedByOther;
    }

    // 先发布原始实现再算成功：替换函数可能在任何线程上立刻被调用。
    if (request.publish != nullptr) {
        request.publish(original, request.context);
    }
    return InlineOutcome::kInstalled;
}

}  // namespace box::hook
