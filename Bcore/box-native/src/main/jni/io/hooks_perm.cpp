#include <fcntl.h>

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

char *hooked_realpath(const char *path, char *resolved) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    if (auto original = g_realpath.get()) {
        return original(final_path, resolved);
    }
    return fallback_realpath(final_path, resolved);
}

}  // namespace box::io
