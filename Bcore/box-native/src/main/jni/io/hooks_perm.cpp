#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <string>

#include "common/syscall_util.h"
#include "io/io.h"

namespace box {

int Io::hooked_chmod(const char *pathname, mode_t mode) {
    const char *path = apply_redirect_buf(pathname);

    ChmodFunc original = reinterpret_cast<ChmodFunc>(Hook::slot_get(g_chmod));
    if (original != nullptr) {
        return original(path, mode);
    }
    return sys_chmod(path, mode);
}

int Io::hooked_fchmod(int fd, mode_t mode) {
    FchmodFunc original = reinterpret_cast<FchmodFunc>(Hook::slot_get(g_fchmod));
    if (original != nullptr) {
        return original(fd, mode);
    }
    return sys_fchmod(fd, mode);
}

int Io::hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    FchmodatFunc original = reinterpret_cast<FchmodatFunc>(Hook::slot_get(g_fchmodat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), mode, flags);
    }
    return sys_fchmodat(at.dirfd, at.path(), mode, flags);
}

// 必须用 std::string 版：realpath 逐组件调 lstat/readlink，会覆盖环形槽。
char *Io::hooked_realpath(const char *path, char *resolved) {
    RealpathFunc original = reinterpret_cast<RealpathFunc>(Hook::slot_get(g_realpath));
    if (original == nullptr) {
        return fallback_realpath(path, resolved);
    }

    std::string storage;
    const char *path_final = apply_redirect(path, storage);

    char *result = original(path_final, resolved);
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

}  // namespace box
