#include <errno.h>
#include <fcntl.h>
#include <sys/time.h>
#include <time.h>
#include <utime.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 属主、时间戳、截断：只改虚拟树里的元数据。
namespace box::io {
namespace {

// 内核只提供 utimensat，其余时间戳接口都折算到它。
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

// 转换时间对；times 为 nullptr 时保持 nullptr（表示"取当前时间"）。
bool convert_pair(const struct timeval times[2], struct timespec out[2]) {
    if (times == nullptr) {
        return true;
    }
    return timeval_to_timespec(&times[0], &out[0]) &&
           timeval_to_timespec(&times[1], &out[1]);
}

// timeval 时间对 + dirfd/路径 -> utimensat。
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

int hooked_chown(const char *pathname, uid_t owner, gid_t group) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_chown), sys_chown, final_path, owner, group);
}

int hooked_lchown(const char *pathname, uid_t owner, gid_t group) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_lchown), sys_lchown, final_path, owner, group);
}

int hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                    int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_fchownat), sys_fchownat, at.dirfd, at.path(), owner,
                    group, flags);
}

int hooked_utime(const char *pathname, const struct utimbuf *times) {
    const char *final_path = apply_redirect_buf(pathname);
    if (auto original = pick_original(g_utime)) {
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
    const char *final_path = apply_redirect_buf(pathname);
    if (auto original = pick_original(g_utimes)) {
        return original(final_path, times);
    }
    return utimes_via_syscall(AT_FDCWD, final_path, times, 0);
}

int hooked_lutimes(const char *pathname, const struct timeval times[2]) {
    const char *final_path = apply_redirect_buf(pathname);
    if (auto original = pick_original(g_lutimes)) {
        return original(final_path, times);
    }
    return utimes_via_syscall(AT_FDCWD, final_path, times, AT_SYMLINK_NOFOLLOW);
}

int hooked_futimesat(int dirfd, const char *pathname, const struct timeval times[2]) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    if (auto original = pick_original(g_futimesat)) {
        return original(at.dirfd, at.path(), times);
    }
    return utimes_via_syscall(at.dirfd, at.path(), times, 0);
}

int hooked_utimensat(int dirfd, const char *pathname,
                     const struct timespec times[2], int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_utimensat), sys_utimensat, at.dirfd, at.path(), times,
                    flags);
}

// truncate 与 truncate64 是两个独立符号，任一槽已发布就优先用它。
int hooked_truncate(const char *pathname, off64_t length) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_truncate, g_truncate_legacy), sys_truncate,
                    final_path, length);
}

}  // namespace box::io
