#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "path_util.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_chmod(const char *pathname, mode_t mode) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_chmod), sys_chmod, final_path, mode);
}

// fd 已与路径解耦，无需重定向。
int hooked_fchmod(int fd, mode_t mode) {
    return dispatch(pick_original(g_fchmod), sys_fchmod, fd, mode);
}

int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_fchmodat), sys_fchmodat, at.dirfd, at.path(), mode,
                    flags);
}

// realpath 的返回值要反向映射，否则会把虚拟根路径泄露给上层。不能用
// apply_redirect_buf：bionic 的 realpath 逐组件调用已被 hook 的 lstat/readlink，
// 线程局部槽会被内部调用覆盖。
char *hooked_realpath(const char *path, char *resolved) {
    auto original = pick_original(g_realpath);
    if (original == nullptr) {
        return fallback_realpath(path, resolved);
    }

    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    char *result = original(final_path, resolved);
    if (result == nullptr) {
        return nullptr;
    }

    // 线程局部：so 加载期间 realpath 调用密集，hook 线程栈可能很小。
    thread_local char reversed[PATH_MAX];
    if (!reverse_redirect_into(result, reversed, sizeof(reversed))) {
        return result;
    }

    if (resolved != nullptr) {
        // 契约要求调用方缓冲至少 PATH_MAX。
        const size_t length = strnlen(reversed, PATH_MAX - 1);
        memcpy(resolved, reversed, length);
        resolved[length] = '\0';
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
