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
        return false;
    }

    const char *last_byte = static_cast<const char *>(target) + patch_size - 1;
    Dl_info last{};
    if (dladdr(last_byte, &last) == 0 || last.dli_saddr == nullptr) {
        return false;
    }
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
        return InlineOutcome::kFailed;
    }

    dobby_dummy_func_t original = nullptr;
    if (DobbyHook(request.target, request.replacement, &original) != 0) {
        // 重复 DobbyHook 是最常见的失败；「早已是我们补的」还是「请求有问题」只有
        // 分发器的入口记录能回答，故一律 kFailed 交给它定性。
        return InlineOutcome::kFailed;
    }
    if (original == nullptr) {
        DobbyDestroy(request.target);
        return InlineOutcome::kFailed;
    }
    if (original == request.target) {
        // 入口被原样回填：转发就是跳回自己。
        DobbyDestroy(request.target);
        return InlineOutcome::kHookedByOther;
    }

    // 先发布再算成功：替换函数可能在任何线程立刻被调用。
    if (request.publish != nullptr) {
        request.publish(original, request.context);
    }
    return InlineOutcome::kInstalled;
}

}  // namespace box::hook
