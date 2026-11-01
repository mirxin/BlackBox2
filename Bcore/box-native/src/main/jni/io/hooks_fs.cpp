#include <fcntl.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_unlink(const char *pathname) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_unlink.get()) {
        return original(final_path);
    }
    return sys_unlink(final_path);
}

int hooked_unlinkat(int dirfd, const char *pathname, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    if (auto original = g_unlinkat.get()) {
        return original(at.dirfd, at.path(), flags);
    }
    return sys_unlinkat(at.dirfd, at.path(), flags);
}

int hooked_remove(const char *pathname) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_remove.get()) {
        return original(final_path);
    }
    return sys_remove(final_path);
}

int hooked_rename(const char *oldpath, const char *newpath) {
    // 两个路径各占一个环形槽位（见 apply_redirect_buf），互不覆盖。
    const char *old_final = apply_redirect_buf(oldpath);
    const char *new_final = apply_redirect_buf(newpath);

    if (auto original = g_rename.get()) {
        return original(old_final, new_final);
    }
    return sys_rename(old_final, new_final);
}

int hooked_renameat(int olddirfd, const char *oldpath, int newdirfd,
                    const char *newpath) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);

    if (auto original = g_renameat.get()) {
        return original(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path());
    }
    return sys_renameat(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path());
}

int hooked_renameat2(int olddirfd, const char *oldpath, int newdirfd,
                     const char *newpath, unsigned int flags) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);

    if (auto original = g_renameat2.get()) {
        return original(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(),
                        flags);
    }
    return sys_renameat2(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(),
                         flags);
}

int hooked_mkdir(const char *pathname, mode_t mode) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_mkdir.get()) {
        return original(final_path, mode);
    }
    return sys_mkdir(final_path, mode);
}

int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    if (auto original = g_mkdirat.get()) {
        return original(at.dirfd, at.path(), mode);
    }
    return sys_mkdirat(at.dirfd, at.path(), mode);
}

int hooked_rmdir(const char *pathname) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_rmdir.get()) {
        return original(final_path);
    }
    return sys_rmdir(final_path);
}

int hooked_mknod(const char *pathname, mode_t mode, dev_t dev) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_mknod.get()) {
        return original(final_path, mode, dev);
    }
    return sys_mknod(final_path, mode, dev);
}

int hooked_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    if (auto original = g_mknodat.get()) {
        return original(at.dirfd, at.path(), mode, dev);
    }
    return sys_mknodat(at.dirfd, at.path(), mode, dev);
}

int hooked_mkfifo(const char *pathname, mode_t mode) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_mkfifo.get()) {
        return original(final_path, mode);
    }
    return sys_mkfifo(final_path, mode);
}

int hooked_mkfifoat(int dirfd, const char *pathname, mode_t mode) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    if (auto original = g_mkfifoat.get()) {
        return original(at.dirfd, at.path(), mode);
    }
    return sys_mkfifoat(at.dirfd, at.path(), mode);
}

}  // namespace box::io
