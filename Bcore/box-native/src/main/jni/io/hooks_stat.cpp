#include <errno.h>
#include <fcntl.h>
#include <sys/syscall.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"
#include "view_filter.h"

#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
// io/syscall_util.h 没封装 fstat；老 NDK 头里不一定有 SYS_fstat（arm64 一直是 80）。
#ifndef SYS_fstat
#ifdef __NR_fstat
#define SYS_fstat __NR_fstat
#else
#define SYS_fstat 80
#endif
#endif

namespace box::io {
namespace {

// 检测方可以自己拼出镜像路径直接 stat，按路径查身份这一侧也要盖住。
inline const char *view_path(const char *path) {
    const char *mapped = filter_path_view(path);
    return mapped != nullptr ? mapped : path;
}

}  // namespace

int hooked_access(const char *pathname, int mode) {
    const char *final_path = view_path(apply_redirect_buf(pathname));
    return dispatch(pick_original(g_access), sys_access, final_path, mode);
}

int hooked_faccessat(int dirfd, const char *pathname, int mode, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_faccessat), sys_faccessat, at.dirfd,
                    view_path(at.path()), mode, flags);
}


int hooked_stat(const char *pathname, struct stat *buf) {
    const char *final_path = view_path(apply_redirect_buf(pathname));
    if (auto original = pick_original(g_stat, g_stat64)) {
        return original(final_path, buf);
    }
    return sys_fstatat(AT_FDCWD, final_path, buf, 0);
}

int hooked_lstat(const char *pathname, struct stat *buf) {
    const char *final_path = view_path(apply_redirect_buf(pathname));
    if (auto original = pick_original(g_lstat, g_lstat64)) {
        return original(final_path, buf);
    }
    return sys_fstatat(AT_FDCWD, final_path, buf, AT_SYMLINK_NOFOLLOW);
}

// 按 fd 查身份的三个入口：open → fstat → 比大小/inode 是最廉价的穿透手法。
int hooked_fstat(int fd, struct stat *buf) {
    int result;
    if (auto original = pick_original(g_fstat, g_fstat64)) {
        result = original(fd, buf);
    } else {
        result = static_cast<int>(syscall(SYS_fstat, fd, buf));
    }
    if (result == 0) {
        filter_fd_stat(fd, buf);
    }
    return result;
}

int hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const int result = dispatch(pick_original(g_fstatat, g_fstatat64), sys_fstatat,
                                at.dirfd, view_path(at.path()), buf, flags);
    if (result == 0 && (flags & AT_EMPTY_PATH) != 0 &&
        (at.path() == nullptr || at.path()[0] == '\0')) {
        filter_fd_stat(at.dirfd, buf);
    }
    return result;
}

int hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                 struct statx *buf) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const int result = dispatch(pick_original(g_statx), sys_statx, at.dirfd,
                                view_path(at.path()), flags, mask, buf);
    if (result == 0 && (flags & AT_EMPTY_PATH) != 0 &&
        (at.path() == nullptr || at.path()[0] == '\0')) {
        filter_fd_statx(at.dirfd, buf);
    }
    return result;
}

int hooked_statfs(const char *pathname, struct statfs *buf) {
    const char *final_path = view_path(apply_redirect_buf(pathname));
    return dispatch(pick_original(g_statfs, g_statfs64), sys_statfs, final_path, buf);
}

int hooked_statvfs(const char *pathname, struct statvfs *buf) {
    const char *final_path = view_path(apply_redirect_buf(pathname));
    return dispatch(pick_original(g_statvfs, g_statvfs64), sys_statvfs, final_path, buf);
}

// pathconf 没有裸 syscall 可降级，trampoline 缺失时只能报 ENOSYS。
long hooked_pathconf(const char *pathname, int name) {
    const char *final_path = view_path(apply_redirect_buf(pathname));
    if (auto original = pick_original(g_pathconf)) {
        return original(final_path, name);
    }
    errno = ENOSYS;
    return -1;
}

}  // namespace box::io
