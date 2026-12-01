#include <errno.h>
#include <fcntl.h>
#include <sys/syscall.h>

#include "common/syscall_util.h"
#include "io/io.h"

#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
#ifndef SYS_fstat
#ifdef __NR_fstat
#define SYS_fstat __NR_fstat
#else
#define SYS_fstat 80
#endif
#endif

namespace box {
namespace {

// 按路径查身份这一侧也要盖住：检测方可以自己拼镜像路径直接 stat。
const char *view_path(const char *path) {
    const char *mapped = Io::filter_path_view(path);
    return mapped != nullptr ? mapped : path;
}

}  // namespace

int Io::hooked_access(const char *pathname, int mode) {
    const char *path = view_path(apply_redirect_buf(pathname));

    AccessFunc original = reinterpret_cast<AccessFunc>(Hook::slot_get(g_access));
    if (original != nullptr) {
        return original(path, mode);
    }
    return sys_access(path, mode);
}

int Io::hooked_faccessat(int dirfd, const char *pathname, int mode, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *path = view_path(at.path());

    FaccessatFunc original = reinterpret_cast<FaccessatFunc>(Hook::slot_get(g_faccessat));
    if (original != nullptr) {
        return original(at.dirfd, path, mode, flags);
    }
    return sys_faccessat(at.dirfd, path, mode, flags);
}

int Io::hooked_stat(const char *pathname, struct stat *buf) {
    const char *path = view_path(apply_redirect_buf(pathname));

    StatFunc original = reinterpret_cast<StatFunc>(Hook::slot_get2(g_stat, g_stat64));
    if (original != nullptr) {
        return original(path, buf);
    }
    return sys_fstatat(AT_FDCWD, path, buf, 0);
}

int Io::hooked_lstat(const char *pathname, struct stat *buf) {
    const char *path = view_path(apply_redirect_buf(pathname));

    LstatFunc original = reinterpret_cast<LstatFunc>(Hook::slot_get2(g_lstat, g_lstat64));
    if (original != nullptr) {
        return original(path, buf);
    }
    return sys_fstatat(AT_FDCWD, path, buf, AT_SYMLINK_NOFOLLOW);
}

// open → fstat → 比大小/inode 是最廉价的穿透手法。
int Io::hooked_fstat(int fd, struct stat *buf) {
    FstatFunc original = reinterpret_cast<FstatFunc>(Hook::slot_get2(g_fstat, g_fstat64));
    const int result = original != nullptr
                               ? original(fd, buf)
                               : static_cast<int>(syscall(SYS_fstat, fd, buf));
    if (result == 0) {
        filter_fd_stat(fd, buf);
    }
    return result;
}

int Io::hooked_fstatat(int dirfd, const char *pathname, struct stat *buf, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *path = view_path(at.path());

    FstatatFunc original = reinterpret_cast<FstatatFunc>(Hook::slot_get2(g_fstatat, g_fstatat64));
    const int result = original != nullptr ? original(at.dirfd, path, buf, flags)
                                           : sys_fstatat(at.dirfd, path, buf, flags);
    // AT_EMPTY_PATH 走的是 fd 身份：解析结果必须和 fstat 一样过视图修正。
    if (result == 0 && (flags & AT_EMPTY_PATH) != 0 &&
        (path == nullptr || path[0] == '\0')) {
        filter_fd_stat(at.dirfd, buf);
    }
    return result;
}

int Io::hooked_statx(int dirfd, const char *pathname, int flags, unsigned int mask,
                     struct statx *buf) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *path = view_path(at.path());

    StatxFunc original = reinterpret_cast<StatxFunc>(Hook::slot_get(g_statx));
    const int result = original != nullptr
                               ? original(at.dirfd, path, flags, mask, buf)
                               : sys_statx(at.dirfd, path, flags, mask, buf);
    if (result == 0 && (flags & AT_EMPTY_PATH) != 0 &&
        (path == nullptr || path[0] == '\0')) {
        filter_fd_statx(at.dirfd, buf);
    }
    return result;
}

int Io::hooked_statfs(const char *pathname, struct statfs *buf) {
    const char *path = view_path(apply_redirect_buf(pathname));

    StatfsFunc original = reinterpret_cast<StatfsFunc>(Hook::slot_get2(g_statfs, g_statfs64));
    if (original != nullptr) {
        return original(path, buf);
    }
    return sys_statfs(path, buf);
}

int Io::hooked_statvfs(const char *pathname, struct statvfs *buf) {
    const char *path = view_path(apply_redirect_buf(pathname));

    StatvfsFunc original = reinterpret_cast<StatvfsFunc>(Hook::slot_get2(g_statvfs, g_statvfs64));
    if (original != nullptr) {
        return original(path, buf);
    }
    return sys_statvfs(path, buf);
}

long Io::hooked_pathconf(const char *pathname, int name) {
    const char *path = view_path(apply_redirect_buf(pathname));

    PathconfFunc original = reinterpret_cast<PathconfFunc>(Hook::slot_get(g_pathconf));
    if (original != nullptr) {
        return original(path, name);
    }
    errno = ENOSYS;
    return -1;
}

}  // namespace box
