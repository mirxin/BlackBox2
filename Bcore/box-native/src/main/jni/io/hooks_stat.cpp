#include <fcntl.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_access(const char *pathname, int mode) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_access.get()) {
        return original(final_path, mode);
    }
    return sys_access(final_path, mode);
}

int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_faccessat.get()) {
        return original(at.dirfd, at.path(), mode, flags);
    }
    return sys_faccessat(at.dirfd, at.path(), mode, flags);
}

int hooked_stat(const char *pathname, struct stat *buf) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_stat.get()) {
        return original(final_path, buf);
    }
    return sys_fstatat(AT_FDCWD, final_path, buf, 0);
}

int hooked_lstat(const char *pathname, struct stat *buf) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lstat.get()) {
        return original(final_path, buf);
    }
    return sys_fstatat(AT_FDCWD, final_path, buf, AT_SYMLINK_NOFOLLOW);
}

int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_fstatat.get()) {
        return original(at.dirfd, at.path(), buf, flags);
    }
    return sys_fstatat(at.dirfd, at.path(), buf, flags);
}

int hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                 struct statx *buf) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_statx.get()) {
        return original(at.dirfd, at.path(), flags, mask, buf);
    }
    return sys_statx(at.dirfd, at.path(), flags, mask, buf);
}

int hooked_statfs(const char *pathname, struct statfs *buf) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_statfs.get()) {
        return original(final_path, buf);
    }
    return sys_statfs(final_path, buf);
}

int hooked_statvfs(const char *pathname, struct statvfs *buf) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_statvfs.get()) {
        return original(final_path, buf);
    }
    return sys_statvfs(final_path, buf);
}

long hooked_pathconf(const char *pathname, int name) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_pathconf.get()) {
        return original(final_path, name);
    }
    errno = ENOSYS;
    return -1;
}

}  // namespace box::io
