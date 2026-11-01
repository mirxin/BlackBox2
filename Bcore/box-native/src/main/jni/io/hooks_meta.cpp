#include <errno.h>
#include <fcntl.h>
#include <sys/time.h>
#include <time.h>
#include <utime.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 属主、时间戳、截断：都只改虚拟树里的元数据。
namespace box::io {
namespace {

// 内核只提供 utimensat，其余时间戳接口都是它的薄封装（bionic 同样如此）。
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

}  // namespace

int hooked_chown(const char *pathname, uid_t owner, gid_t group) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_chown.get()) {
        return original(final_path, owner, group);
    }
    return sys_chown(final_path, owner, group);
}

int hooked_lchown(const char *pathname, uid_t owner, gid_t group) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lchown.get()) {
        return original(final_path, owner, group);
    }
    return sys_lchown(final_path, owner, group);
}

int hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                    int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_fchownat.get()) {
        return original(at.dirfd, at.path(), owner, group, flags);
    }
    return sys_fchownat(at.dirfd, at.path(), owner, group, flags);
}

int hooked_utime(const char *pathname, const struct utimbuf *times) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_utime.get()) {
        return original(final_path, times);
    }
    if (times == nullptr) {
        return sys_utimensat(AT_FDCWD, final_path, nullptr, 0);
    }
    const struct timespec converted[2] = {
            {times->actime, 0},
            {times->modtime, 0},
    };
    return sys_utimensat(AT_FDCWD, final_path, converted, 0);
}

int hooked_utimes(const char *pathname, const struct timeval times[2]) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_utimes.get()) {
        return original(final_path, times);
    }
    struct timespec converted[2];
    if (!convert_pair(times, converted)) {
        errno = EINVAL;
        return -1;
    }
    return sys_utimensat(AT_FDCWD, final_path, times == nullptr ? nullptr : converted, 0);
}

int hooked_lutimes(const char *pathname, const struct timeval times[2]) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lutimes.get()) {
        return original(final_path, times);
    }
    struct timespec converted[2];
    if (!convert_pair(times, converted)) {
        errno = EINVAL;
        return -1;
    }
    return sys_utimensat(AT_FDCWD, final_path, times == nullptr ? nullptr : converted,
                         AT_SYMLINK_NOFOLLOW);
}

int hooked_futimesat(int dirfd, const char *pathname,
                     const struct timeval times[2]) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_futimesat.get()) {
        return original(at.dirfd, at.path(), times);
    }
    struct timespec converted[2];
    if (!convert_pair(times, converted)) {
        errno = EINVAL;
        return -1;
    }
    return sys_utimensat(at.dirfd, at.path(), times == nullptr ? nullptr : converted, 0);
}

int hooked_utimensat(int dirfd, const char *pathname,
                     const struct timespec times[2], int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_utimensat.get()) {
        return original(at.dirfd, at.path(), times, flags);
    }
    return sys_utimensat(at.dirfd, at.path(), times, flags);
}

int hooked_truncate(const char *pathname, off64_t length) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    // truncate 与 truncate64 是两个独立符号，任一槽已发布就优先用它。
    if (auto original = g_truncate.get()) {
        return original(final_path, length);
    }
    if (auto original = g_truncate_legacy.get()) {
        return original(final_path, length);
    }
    return sys_truncate(final_path, length);
}

}  // namespace box::io
