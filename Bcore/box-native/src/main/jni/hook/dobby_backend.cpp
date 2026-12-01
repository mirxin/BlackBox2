#include "hook/backends.h"

#include <dlfcn.h>

#include "log.h"

namespace box {

size_t dobby_patch_size(const void *from, const void *to) {
    const uintptr_t from_addr = reinterpret_cast<uintptr_t>(from);
    const uintptr_t to_addr = reinterpret_cast<uintptr_t>(to);
    const uintptr_t distance =
            from_addr > to_addr ? from_addr - to_addr : to_addr - from_addr;
    constexpr uintptr_t kAdrpRange = static_cast<uintptr_t>(1) << 32;
    return distance < kAdrpRange ? 12 : 16;
}

bool dobby_has_room(const void *target, size_t patch_size) {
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

Hook::InlineOutcome dobby_install(const Hook::Install &request) noexcept {
    if (request.target == nullptr) {
        LOGE("hook %s: symbol not found", request.symbol);
        return Hook::InlineOutcome::kFailed;
    }
    if (request.replacement == nullptr) {
        LOGE("hook %s: null replacement", request.symbol);
        return Hook::InlineOutcome::kFailed;
    }

    const size_t patch_size =
            dobby_patch_size(request.target, reinterpret_cast<const void *>(request.replacement));
    if (!dobby_has_room(request.target, patch_size)) {
        return Hook::InlineOutcome::kFailed;
    }

    dobby_dummy_func_t original = nullptr;
    if (DobbyHook(request.target, request.replacement, &original) != 0) {
        // 重复 DobbyHook 是最常见失败；是「我们补过」还是「请求有问题」只有分发器的
        // 入口记录能定性。
        return Hook::InlineOutcome::kFailed;
    }
    if (original == nullptr) {
        DobbyDestroy(request.target);
        return Hook::InlineOutcome::kFailed;
    }
    if (original == request.target) {
        DobbyDestroy(request.target);
        return Hook::InlineOutcome::kHookedByOther;
    }

    if (request.publish != nullptr) {
        request.publish(original, request.context);
    }
    return Hook::InlineOutcome::kInstalled;
}

}  // namespace box
