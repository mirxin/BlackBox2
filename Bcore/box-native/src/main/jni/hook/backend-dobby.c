#include "hook/backends.h"

#include <stdint.h>
#include <string.h>

#include "common/xdl-bridge.h"
#include "log.h"

// Dobby inline 后端的薄封装。
//
// 补丁长度必须与 Dobby 的 GenerateNormalTrampolineBuffer 一致：距离 < 4GB 用
// [adrp, add, br] 共 12 字节，否则 16。

size_t box_hook_dobby_patch_size(const void *from, const void *to) {
    const uintptr_t from_addr = (uintptr_t) from;
    const uintptr_t to_addr = (uintptr_t) to;
    const uintptr_t distance = from_addr > to_addr ? from_addr - to_addr : to_addr - from_addr;
    const uintptr_t adrp_range = (uintptr_t) 1 << 32;
    return distance < adrp_range ? 12 : 16;
}

// 函数比补丁短时 Dobby 会写坏紧邻符号：Android 16 的 symlink 仅 12 字节，其后是
// sysconf，16 字节补丁压过去即 SIGILL。
//
// 判据：补丁前后两端都必须落在同一个「dladdr 认得的符号」里。
bool box_hook_dobby_has_room(const void *target, size_t patch_size) {
    xdl_info_t self;
    memset(&self, 0, sizeof(self));
    // 用 box_xdl_address_info 而不是 dladdr：系统库里那些「刚够放 12/16 字节补丁」的
    // 符号常常是 hidden 的（.symtab 里才有），dladdr 只查 .dynsym，对它们返回 0，
    // 于是这里会把本来装得下的目标误判成「装不下」。
    if (!box_xdl_address_info((void *)target, &self) || self.dli_saddr == NULL) {
        return false;
    }
    if (self.dli_saddr != target) {
        return false;
    }

    const char *last_byte = (const char *) target + patch_size - 1;
    xdl_info_t last;
    memset(&last, 0, sizeof(last));
    if (!box_xdl_address_info((void *)last_byte, &last) || last.dli_saddr == NULL) {
        return false;
    }
    return last.dli_saddr == self.dli_saddr;
}

box_hook_inline_outcome_t box_hook_dobby_install(const box_hook_install_t *request) {
    if (request->target == NULL) {
        LOGE("hook %s: symbol not found", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (request->replacement == NULL) {
        LOGE("hook %s: null replacement", request->symbol);
        return BOX_HOOK_INLINE_FAILED;
    }

    const size_t patch_size =
            box_hook_dobby_patch_size(request->target, (const void *) request->replacement);
    if (!box_hook_dobby_has_room(request->target, patch_size)) {
        return BOX_HOOK_INLINE_FAILED;
    }

    dobby_dummy_func_t original = NULL;
    if (DobbyHook(request->target, request->replacement, &original) != 0) {
        // 重复 DobbyHook 是最常见失败；是「我们补过」还是「请求有问题」只有分发器的
        // 入口记录能定性。
        return BOX_HOOK_INLINE_FAILED;
    }
    if (original == NULL) {
        DobbyDestroy(request->target);
        return BOX_HOOK_INLINE_FAILED;
    }
    if (original == request->target) {
        DobbyDestroy(request->target);
        return BOX_HOOK_INLINE_HOOKED_BY_OTHER;
    }

    if (request->publish != NULL) {
        request->publish(original, request->context);
    }
    return BOX_HOOK_INLINE_INSTALLED;
}
