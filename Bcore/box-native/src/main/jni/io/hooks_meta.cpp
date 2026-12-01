#include <errno.h>

#include "common/syscall_util.h"
#include "io/io.h"

namespace box {
namespace {

bool timeval_to_timespec(const struct timeval *source, struct timespec *target) {
    if (source == nullptr) {
        return true;
    }
    if (source->tv_usec < 0 || source->tv_usec >= 1000000) {
        return false;
    }
    target->tv_sec = source->tv_sec;
    target->tv_nsec = source->tv_usec * 1000;
    return true;
}

bool convert_pair(const struct timeval times[2], struct timespec out[2]) {
    if (times == nullptr) {
        return true;
    }
    return timeval_to_timespec(&times[0], &out[0]) &&
           timeval_to_timespec(&times[1], &out[1]);
}

int utimes_via_syscall(int dirfd, const char *path, const struct timeval times[2],
                       int flags) {
    struct timespec converted[2];
    if (!convert_pair(times, converted)) {
        errno = EINVAL;
        return -1;
    }
    return sys_utimensat(dirfd, path, times == nullptr ? nullptr : converted, flags);
}

}  // namespace

int Io::hooked_chown(const char *pathname, uid_t owner, gid_t group) {
    const char *path = apply_redirect_buf(pathname);

    ChownFunc original = reinterpret_cast<ChownFunc>(Hook::slot_get(g_chown));
    if (original != nullptr) {
        return original(path, owner, group);
    }
    return sys_chown(path, owner, group);
}

int Io::hooked_lchown(const char *pathname, uid_t owner, gid_t group) {
    const char *path = apply_redirect_buf(pathname);

    LchownFunc original = reinterpret_cast<LchownFunc>(Hook::slot_get(g_lchown));
    if (original != nullptr) {
        return original(path, owner, group);
    }
    return sys_lchown(path, owner, group);
}

int Io::hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                        int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    FchownatFunc original = reinterpret_cast<FchownatFunc>(Hook::slot_get(g_fchownat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), owner, group, flags);
    }
    return sys_fchownat(at.dirfd, at.path(), owner, group, flags);
}

int Io::hooked_utime(const char *pathname, const struct utimbuf *times) {
    const char *path = apply_redirect_buf(pathname);

    UtimeFunc original = reinterpret_cast<UtimeFunc>(Hook::slot_get(g_utime));
    if (original != nullptr) {
        return original(path, times);
    }
    if (times == nullptr) {
        return sys_utimensat(AT_FDCWD, path, nullptr, 0);
    }
    const struct timespec converted[2] = {
            {times->actime, 0},
            {times->modtime, 0},
    };
    return sys_utimensat(AT_FDCWD, path, converted, 0);
}

int Io::hooked_utimes(const char *pathname, const struct timeval times[2]) {
    const char *path = apply_redirect_buf(pathname);

    UtimesFunc original = reinterpret_cast<UtimesFunc>(Hook::slot_get(g_utimes));
    if (original != nullptr) {
        return original(path, times);
    }
    return utimes_via_syscall(AT_FDCWD, path, times, 0);
}

int Io::hooked_lutimes(const char *pathname, const struct timeval times[2]) {
    const char *path = apply_redirect_buf(pathname);

    LutimesFunc original = reinterpret_cast<LutimesFunc>(Hook::slot_get(g_lutimes));
    if (original != nullptr) {
        return original(path, times);
    }
    return utimes_via_syscall(AT_FDCWD, path, times, AT_SYMLINK_NOFOLLOW);
}

int Io::hooked_futimesat(int dirfd, const char *pathname, const struct timeval times[2]) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    FutimesatFunc original = reinterpret_cast<FutimesatFunc>(Hook::slot_get(g_futimesat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), times);
    }
    return utimes_via_syscall(at.dirfd, at.path(), times, 0);
}

int Io::hooked_utimensat(int dirfd, const char *pathname,
                         const struct timespec times[2], int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    UtimensatFunc original = reinterpret_cast<UtimensatFunc>(Hook::slot_get(g_utimensat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), times, flags);
    }
    return sys_utimensat(at.dirfd, at.path(), times, flags);
}

int Io::hooked_truncate(const char *pathname, off64_t length) {
    const char *path = apply_redirect_buf(pathname);

    TruncateFunc original =
            reinterpret_cast<TruncateFunc>(Hook::slot_get2(g_truncate, g_truncate_legacy));
    if (original != nullptr) {
        return original(path, length);
    }
    return sys_truncate(path, length);
}

}  // namespace box
