#include <limits.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

namespace box {
namespace {

const char *redirect_symlink_target_buf(const char *target) {
    if (target == nullptr || target[0] != '/') {
        return target;
    }
    return Io::apply_redirect_buf(target);
}

// 反向映射 readlink 结果：截断不补 NUL（bionic 语义），缓冲放线程局部。
ssize_t reverse_readlink_result(ssize_t n, char *buf, size_t bufsiz) {
    if (n <= 0 || buf == nullptr || static_cast<size_t>(n) >= PATH_MAX || bufsiz == 0) {
        return n;
    }

    thread_local char target[PATH_MAX];
    thread_local char reversed[PATH_MAX];
    memcpy(target, buf, static_cast<size_t>(n));
    target[n] = '\0';

    // crc 的镜像路径由 path_view 过滤器改回模块路径。
    const char *view = Io::filter_path_view(target);
    if (view != nullptr) {
        const size_t view_length = strlen(view);
        const size_t view_copied = view_length > bufsiz ? bufsiz : view_length;
        memcpy(buf, view, view_copied);
        return static_cast<ssize_t>(view_copied);
    }

    if (!Io::reverse_redirect_into(target, reversed, sizeof(reversed))) {
        return n;
    }

    const size_t length = strlen(reversed);
    const size_t copied = length > bufsiz ? bufsiz : length;
    memcpy(buf, reversed, copied);
    return static_cast<ssize_t>(copied);
}

}  // namespace

int Io::hooked_link(const char *oldpath, const char *newpath) {
    const char *old_final = apply_redirect_buf(oldpath);
    const char *new_final = apply_redirect_buf(newpath);

    LinkFunc original = reinterpret_cast<LinkFunc>(Hook::slot_get(g_link));
    if (original != nullptr) {
        return original(old_final, new_final);
    }
    return sys_link(old_final, new_final);
}

int Io::hooked_linkat(int olddirfd, const char *oldpath, int newdirfd,
                      const char *newpath, int flags) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);

    LinkatFunc original = reinterpret_cast<LinkatFunc>(Hook::slot_get(g_linkat));
    if (original != nullptr) {
        return original(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(), flags);
    }
    return sys_linkat(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(), flags);
}

int Io::hooked_symlink(const char *target, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const char *final_link = apply_redirect_buf(linkpath);

    SymlinkFunc original = reinterpret_cast<SymlinkFunc>(Hook::slot_get(g_symlink));
    if (original != nullptr) {
        return original(final_target, final_link);
    }
    return sys_symlink(final_target, final_link);
}

int Io::hooked_symlinkat(const char *target, int newdirfd, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const AtPathView link_at = redirect_at_path_buf(newdirfd, linkpath);

    SymlinkatFunc original = reinterpret_cast<SymlinkatFunc>(Hook::slot_get(g_symlinkat));
    if (original != nullptr) {
        return original(final_target, link_at.dirfd, link_at.path());
    }
    return sys_symlinkat(final_target, link_at.dirfd, link_at.path());
}

ssize_t Io::hooked_readlink(const char *pathname, char *buf, size_t bufsiz) {
    const char *path = apply_redirect_buf(pathname);

    ReadlinkFunc original = reinterpret_cast<ReadlinkFunc>(Hook::slot_get(g_readlink));
    const ssize_t n = original != nullptr ? original(path, buf, bufsiz)
                                          : sys_readlink(path, buf, bufsiz);
    return reverse_readlink_result(n, buf, bufsiz);
}

ssize_t Io::hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    ReadlinkatFunc original = reinterpret_cast<ReadlinkatFunc>(Hook::slot_get(g_readlinkat));
    const ssize_t n = original != nullptr
                              ? original(at.dirfd, at.path(), buf, bufsiz)
                              : sys_readlinkat(at.dirfd, at.path(), buf, bufsiz);
    return reverse_readlink_result(n, buf, bufsiz);
}

// FORTIFY：上限取 buflen/bufsiz 较小值，否则反向映射会写穿调用者缓冲。
ssize_t Io::hooked_readlink_chk(const char *pathname, char *buf, size_t bufsiz,
                                size_t buflen) {
    const char *path = apply_redirect_buf(pathname);
    const size_t limit = bufsiz < buflen ? bufsiz : buflen;

    ReadlinkChkFunc original = reinterpret_cast<ReadlinkChkFunc>(Hook::slot_get(g_readlink_chk));
    const ssize_t n = original != nullptr ? original(path, buf, limit, buflen)
                                          : sys_readlink(path, buf, limit);
    return reverse_readlink_result(n, buf, limit);
}

ssize_t Io::hooked_readlinkat_chk(int dirfd, const char *pathname, char *buf,
                                  size_t bufsiz, size_t buflen) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const size_t limit = bufsiz < buflen ? bufsiz : buflen;

    ReadlinkatChkFunc original =
            reinterpret_cast<ReadlinkatChkFunc>(Hook::slot_get(g_readlinkat_chk));
    const ssize_t n = original != nullptr
                              ? original(at.dirfd, at.path(), buf, limit, buflen)
                              : sys_readlinkat(at.dirfd, at.path(), buf, limit);
    return reverse_readlink_result(n, buf, limit);
}

}  // namespace box
