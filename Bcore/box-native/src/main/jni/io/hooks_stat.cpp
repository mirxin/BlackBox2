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
// fstat 没有 io/syscall_util.h 里的封装，trampoline 缺失时直接打裸 syscall。
// 老 NDK 头里不一定有 SYS_fstat（arm64 上一直是 80）。
#ifndef SYS_fstat
#ifdef __NR_fstat
#define SYS_fstat __NR_fstat
#else
#define SYS_fstat 80
#endif
#endif

namespace box::io {
namespace {

// 路径视图：把“虚拟身份路径”映射回真实文件。目前唯一的消费者是 crc——它把
// 模块的只读 open 换成镜像文件之后，任何拿到过镜像路径的代码（比如先 readlink
// 再 stat）都不该看见镜像的真实大小/inode。
//
// 这是防御性的一道：crc 的 readlink 过滤器已经把镜像路径改回模块路径了，走正常
// 链路不会有人拿到镜像路径。但检测方可以自己拼路径（枚举目录拿到文件名后直接
// stat），所以按路径查身份这一侧也要盖住。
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

// 四个"按路径查身份"的入口：路径本身（crc 改的是 open 的目标而不是路径）不需要
// 修正，但**镜像路径**需要——见 view_path 的说明。真正需要按 fd 修正的入口见
// 下面的 hooked_fstat。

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

// fstat / fstatat(AT_EMPTY_PATH) / statx(AT_EMPTY_PATH) 原先都没被 hook（io 全表
// 里没有这三个按 fd 查身份的入口）。crc 把模块的只读 open 换成镜像文件之后，
// "open -> fstat -> 比大小/比 inode" 是最廉价也最常见的穿透手法：镜像比真实模块
// 多 4KB slack、st_ino 也完全不同，一次 fstat 就能看穿重定向。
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

// pathconf 没有可用的裸 syscall 降级：trampoline 缺失时只能明确报 ENOSYS。
long hooked_pathconf(const char *pathname, int name) {
    const char *final_path = view_path(apply_redirect_buf(pathname));
    if (auto original = pick_original(g_pathconf)) {
        return original(final_path, name);
    }
    errno = ENOSYS;
    return -1;
}

}  // namespace box::io
