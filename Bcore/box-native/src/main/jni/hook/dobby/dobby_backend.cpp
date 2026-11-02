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

bool dobby_install(const HookInstall &request) noexcept {
    if (request.target == nullptr) {
        LOGE("hook %s: symbol not found", request.symbol);
        return false;
    }
    if (request.replacement == nullptr) {
        LOGE("hook %s: null replacement", request.symbol);
        return false;
    }

    const size_t patch_size = trampoline_patch_size(
        request.target, reinterpret_cast<const void *>(request.replacement));
    if (!has_room_for_patch(request.target, patch_size)) {
        LOGW("skip %s: function too small for a %zu-byte patch (would clobber neighbour)",
             request.symbol, patch_size);
        return false;
    }

    dobby_dummy_func_t original = nullptr;
    const int ret = DobbyHook(request.target, request.replacement, &original);
    if (ret != 0) {
        LOGE("hook %s failed: %d", request.symbol, ret);
        return false;
    }
    if (original == nullptr) {
        // 没有 trampoline 就无法安全回退，撤销补丁让函数恢复原状。
        LOGW("hook %s installed without trampoline; rolling back", request.symbol);
        DobbyDestroy(request.target);
        return false;
    }

    // 先发布原始实现再算成功：替换函数可能在任何线程上立刻被调用。
    if (request.publish != nullptr) {
        request.publish(original, request.context);
    }
    return true;
}

}  // namespace box::hook
