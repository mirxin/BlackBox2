#include <limits.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

static const char *redirect_symlink_target_buf(const char *target) {
    if (target == NULL || target[0] != '/') {
        return target;
    }
    return box_io_apply_redirect_buf(target);
}

// 反向映射 readlink 结果：截断不补 NUL（bionic 语义），缓冲放线程局部。
static ssize_t reverse_readlink_result(ssize_t n, char *buf, size_t bufsiz) {
    if (n <= 0 || buf == NULL || (size_t)n >= PATH_MAX || bufsiz == 0) {
        return n;
    }

    // C: 旧的两个 thread_local 数组换成 _Thread_local 静态对象。
    static _Thread_local char g_target[PATH_MAX];
    static _Thread_local char g_reversed[PATH_MAX];
    char *target = g_target;
    char *reversed = g_reversed;
    memcpy(target, buf, (size_t)n);
    target[n] = '\0';

    // crc 的镜像路径由 path_view 过滤器改回模块路径。
    const char *view = box_io_filter_path_view(target);
    if (view != NULL) {
        const size_t view_length = strlen(view);
        const size_t view_copied = view_length > bufsiz ? bufsiz : view_length;
        memcpy(buf, view, view_copied);
        return (ssize_t)view_copied;
    }

    if (!box_io_reverse_redirect_into(target, reversed, sizeof(g_reversed))) {
        return n;
    }

    const size_t length = strlen(reversed);
    const size_t copied = length > bufsiz ? bufsiz : length;
    memcpy(buf, reversed, copied);
    return (ssize_t)copied;
}

int hooked_link(const char *oldpath, const char *newpath) {
    const char *old_final = box_io_apply_redirect_buf(oldpath);
    const char *new_final = box_io_apply_redirect_buf(newpath);

    box_io_link_fn original = (box_io_link_fn)box_hook_slot_get(&g_io_link);
    if (original != NULL) {
        return original(old_final, new_final);
    }
    return sys_link(old_final, new_final);
}

int hooked_linkat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                  int flags) {
    const box_io_at_path_view_t old_at = box_io_redirect_at_path_buf(olddirfd, oldpath);
    const box_io_at_path_view_t new_at = box_io_redirect_at_path_buf(newdirfd, newpath);
    const char *old_final = box_io_at_path_view_path(&old_at);
    const char *new_final = box_io_at_path_view_path(&new_at);

    box_io_linkat_fn original = (box_io_linkat_fn)box_hook_slot_get(&g_io_linkat);
    if (original != NULL) {
        return original(old_at.dirfd, old_final, new_at.dirfd, new_final, flags);
    }
    return sys_linkat(old_at.dirfd, old_final, new_at.dirfd, new_final, flags);
}

int hooked_symlink(const char *target, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const char *final_link = box_io_apply_redirect_buf(linkpath);

    box_io_symlink_fn original = (box_io_symlink_fn)box_hook_slot_get(&g_io_symlink);
    if (original != NULL) {
        return original(final_target, final_link);
    }
    return sys_symlink(final_target, final_link);
}

int hooked_symlinkat(const char *target, int newdirfd, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const box_io_at_path_view_t link_at = box_io_redirect_at_path_buf(newdirfd, linkpath);
    const char *final_link = box_io_at_path_view_path(&link_at);

    box_io_symlinkat_fn original = (box_io_symlinkat_fn)box_hook_slot_get(&g_io_symlinkat);
    if (original != NULL) {
        return original(final_target, link_at.dirfd, final_link);
    }
    return sys_symlinkat(final_target, link_at.dirfd, final_link);
}

ssize_t hooked_readlink(const char *pathname, char *buf, size_t bufsiz) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_readlink_fn original = (box_io_readlink_fn)box_hook_slot_get(&g_io_readlink);
    const ssize_t n = original != NULL ? original(path, buf, bufsiz)
                                       : sys_readlink(path, buf, bufsiz);
    return reverse_readlink_result(n, buf, bufsiz);
}

ssize_t hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_readlinkat_fn original = (box_io_readlinkat_fn)box_hook_slot_get(&g_io_readlinkat);
    const ssize_t n = original != NULL ? original(at.dirfd, path, buf, bufsiz)
                                       : sys_readlinkat(at.dirfd, path, buf, bufsiz);
    return reverse_readlink_result(n, buf, bufsiz);
}

// FORTIFY：上限取 buflen/bufsiz 较小值，否则反向映射会写穿调用者缓冲。
ssize_t hooked_readlink_chk(const char *pathname, char *buf, size_t bufsiz, size_t buflen) {
    const char *path = box_io_apply_redirect_buf(pathname);
    const size_t limit = bufsiz < buflen ? bufsiz : buflen;

    box_io_readlink_chk_fn original =
            (box_io_readlink_chk_fn)box_hook_slot_get(&g_io_readlink_chk);
    const ssize_t n = original != NULL ? original(path, buf, limit, buflen)
                                       : sys_readlink(path, buf, limit);
    return reverse_readlink_result(n, buf, limit);
}

ssize_t hooked_readlinkat_chk(int dirfd, const char *pathname, char *buf, size_t bufsiz,
                              size_t buflen) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);
    const size_t limit = bufsiz < buflen ? bufsiz : buflen;

    box_io_readlinkat_chk_fn original =
            (box_io_readlinkat_chk_fn)box_hook_slot_get(&g_io_readlinkat_chk);
    const ssize_t n = original != NULL ? original(at.dirfd, path, buf, limit, buflen)
                                       : sys_readlinkat(at.dirfd, path, buf, limit);
    return reverse_readlink_result(n, buf, limit);
}
