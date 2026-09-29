#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "io_hooks.h"
#include "io_state.h"
#include "path_util.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_chmod(const char *pathname, mode_t mode) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_chmod.get()) {
        return original(final_path, mode);
    }
    return sys_chmod(final_path, mode);
}

int hooked_fchmod(int fd, mode_t mode) {
    // fd 已经与具体路径解耦，无需重定向。
    if (auto original = g_fchmod.get()) {
        return original(fd, mode);
    }
    return sys_fchmod(fd, mode);
}

int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_fchmodat.get()) {
        return original(at.dirfd, at.path(), mode, flags);
    }
    return sys_fchmodat(at.dirfd, at.path(), mode, flags);
}

// realpath 的返回值要做反向映射，否则会把虚拟根路径泄露给上层；
// 还原后的逻辑路径再次经过本模块时仍会映射回同一虚拟路径，往返一致。
char *hooked_realpath(const char *path, char *resolved) {
    auto original = g_realpath.get();
    if (original == nullptr) {
        return fallback_realpath(path, resolved);
    }

    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    char *result = original(final_path, resolved);
    if (result == nullptr) {
        return nullptr;
    }

    std::string reverse_storage;
    const char *reversed = reverse_redirect(result, reverse_storage);
    if (reversed == result) {
        return result;
    }

    if (resolved != nullptr) {
        strcpy(resolved, reversed);
        return resolved;
    }

    char *duplicate = strdup(reversed);
    if (duplicate == nullptr) {
        return result;  // 内存不足时退回虚拟路径，不丢结果
    }
    free(result);
    return duplicate;
}

}  // namespace box::io
