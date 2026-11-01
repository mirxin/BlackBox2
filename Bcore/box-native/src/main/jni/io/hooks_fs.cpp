#include <fcntl.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_unlink(const char *pathname) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_unlink), sys_unlink, final_path);
}

int hooked_unlinkat(int dirfd, const char *pathname, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_unlinkat), sys_unlinkat, at.dirfd, at.path(), flags);
}

int hooked_remove(const char *pathname) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_remove), sys_remove, final_path);
}

int hooked_rename(const char *oldpath, const char *newpath) {
    // 每次 apply_redirect_buf 各占一个环形槽，两个路径互不覆盖。
    const char *old_final = apply_redirect_buf(oldpath);
    const char *new_final = apply_redirect_buf(newpath);
    return dispatch(pick_original(g_rename), sys_rename, old_final, new_final);
}

int hooked_renameat(int olddirfd, const char *oldpath, int newdirfd,
                    const char *newpath) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);
    return dispatch(pick_original(g_renameat), sys_renameat, old_at.dirfd, old_at.path(),
                    new_at.dirfd, new_at.path());
}

int hooked_renameat2(int olddirfd, const char *oldpath, int newdirfd,
                     const char *newpath, unsigned int flags) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);
    return dispatch(pick_original(g_renameat2), sys_renameat2, old_at.dirfd, old_at.path(),
                    new_at.dirfd, new_at.path(), flags);
}

int hooked_mkdir(const char *pathname, mode_t mode) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_mkdir), sys_mkdir, final_path, mode);
}

int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_mkdirat), sys_mkdirat, at.dirfd, at.path(), mode);
}

int hooked_rmdir(const char *pathname) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_rmdir), sys_rmdir, final_path);
}

int hooked_mknod(const char *pathname, mode_t mode, dev_t dev) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_mknod), sys_mknod, final_path, mode, dev);
}

int hooked_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_mknodat), sys_mknodat, at.dirfd, at.path(), mode, dev);
}

int hooked_mkfifo(const char *pathname, mode_t mode) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_mkfifo), sys_mkfifo, final_path, mode);
}

int hooked_mkfifoat(int dirfd, const char *pathname, mode_t mode) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    return dispatch(pick_original(g_mkfifoat), sys_mkfifoat, at.dirfd, at.path(), mode);
}

}  // namespace box::io
