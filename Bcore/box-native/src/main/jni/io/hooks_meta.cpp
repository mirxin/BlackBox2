#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 属主、时间戳、截断：都只改虚拟树里的元数据。
namespace box::io {

int hooked_chown(const char *pathname, uid_t owner, gid_t group) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_chown.get()) {
        return original(final_path, owner, group);
    }
    return unsupported();
}

int hooked_lchown(const char *pathname, uid_t owner, gid_t group) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lchown.get()) {
        return original(final_path, owner, group);
    }
    return unsupported();
}

int hooked_fchownat(int dirfd, const char *pathname, uid_t owner, gid_t group,
                    int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_fchownat.get()) {
        return original(at.dirfd, at.path(), owner, group, flags);
    }
    return unsupported();
}

int hooked_utime(const char *pathname, const struct utimbuf *times) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_utime.get()) {
        return original(final_path, times);
    }
    return unsupported();
}

int hooked_utimes(const char *pathname, const struct timeval times[2]) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_utimes.get()) {
        return original(final_path, times);
    }
    return unsupported();
}

int hooked_lutimes(const char *pathname, const struct timeval times[2]) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lutimes.get()) {
        return original(final_path, times);
    }
    return unsupported();
}

int hooked_futimesat(int dirfd, const char *pathname,
                     const struct timeval times[2]) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_futimesat.get()) {
        return original(at.dirfd, at.path(), times);
    }
    return unsupported();
}

int hooked_utimensat(int dirfd, const char *pathname,
                     const struct timespec times[2], int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_utimensat.get()) {
        return original(at.dirfd, at.path(), times, flags);
    }
    return unsupported();
}

int hooked_truncate(const char *pathname, off64_t length) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_truncate.get()) {
        return original(final_path, length);
    }
    return unsupported();
}

}  // namespace box::io
