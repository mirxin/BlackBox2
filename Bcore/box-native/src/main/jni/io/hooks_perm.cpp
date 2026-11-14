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

int hooked_fchmod(int fd, mode_t mode) {
    return dispatch(pick_original(g_fchmod), sys_fchmod, fd, mode);
}

int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_fchmodat), sys_fchmodat, at.dirfd, at.path(), mode,
                    flags);
}

// 必须用 std::string 版：realpath 逐组件调 lstat/readlink，会覆盖环形槽。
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

    thread_local char reversed[PATH_MAX];
    if (!reverse_redirect_into(result, reversed, sizeof(reversed))) {
        return result;
    }

    if (resolved != nullptr) {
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
