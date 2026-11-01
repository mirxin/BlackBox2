#include <errno.h>
#include <fcntl.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_access(const char *pathname, int mode) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_access), sys_access, final_path, mode);
}

int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_faccessat), sys_faccessat, at.dirfd, at.path(), mode,
                    flags);
}

int hooked_stat(const char *pathname, struct stat *buf) {
    const char *final_path = apply_redirect_buf(pathname);
    if (auto original = pick_original(g_stat, g_stat64)) {
        return original(final_path, buf);
    }
    return sys_fstatat(AT_FDCWD, final_path, buf, 0);
}

int hooked_lstat(const char *pathname, struct stat *buf) {
    const char *final_path = apply_redirect_buf(pathname);
    if (auto original = pick_original(g_lstat, g_lstat64)) {
        return original(final_path, buf);
    }
    return sys_fstatat(AT_FDCWD, final_path, buf, AT_SYMLINK_NOFOLLOW);
}

int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_fstatat, g_fstatat64), sys_fstatat, at.dirfd,
                    at.path(), buf, flags);
}

int hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                 struct statx *buf) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_statx), sys_statx, at.dirfd, at.path(), flags, mask,
                    buf);
}

int hooked_statfs(const char *pathname, struct statfs *buf) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_statfs, g_statfs64), sys_statfs, final_path, buf);
}

int hooked_statvfs(const char *pathname, struct statvfs *buf) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_statvfs, g_statvfs64), sys_statvfs, final_path, buf);
}

// pathconf 没有可用的裸 syscall 降级：trampoline 缺失时只能明确报 ENOSYS。
long hooked_pathconf(const char *pathname, int name) {
    const char *final_path = apply_redirect_buf(pathname);
    if (auto original = pick_original(g_pathconf)) {
        return original(final_path, name);
    }
    errno = ENOSYS;
    return -1;
}

}  // namespace box::io
