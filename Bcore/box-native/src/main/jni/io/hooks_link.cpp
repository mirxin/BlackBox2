#include <limits.h>
#include <string.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 链接与 readlink。
//
// symlink 的目标也做重定向：绝对目标写进虚拟树，避免内核在 open 内部解析符号
// 链接时跳到真实路径、绕过虚拟化。readlink 则做反向映射，让上层仍看到逻辑路径。
namespace box::io {
namespace {

// 把 readlink 写入 buf 的结果反向映射；返回新的长度。
ssize_t reverse_readlink_result(ssize_t n, char *buf, size_t bufsiz) {
    if (n <= 0 || buf == nullptr || static_cast<size_t>(n) >= PATH_MAX) {
        return n;
    }

    char target[PATH_MAX];
    memcpy(target, buf, static_cast<size_t>(n));
    target[n] = '\0';

    char reversed[PATH_MAX];
    if (!reverse_redirect_into(target, reversed, sizeof(reversed))) {
        return n;
    }

    size_t length = strlen(reversed);
    if (length > bufsiz) {
        length = bufsiz;
    }
    memcpy(buf, reversed, length);
    return static_cast<ssize_t>(length);
}

const char *redirect_symlink_target(const char *target, std::string &storage) {
    if (target == nullptr || target[0] != '/') {
        return target;
    }
    return apply_redirect(target, storage);
}

}  // namespace

int hooked_link(const char *oldpath, const char *newpath) {
    std::string old_storage;
    std::string new_storage;
    const char *old_final = apply_redirect(oldpath, old_storage);
    const char *new_final = apply_redirect(newpath, new_storage);

    if (auto original = g_link.get()) {
        return original(old_final, new_final);
    }
    return sys_link(old_final, new_final);
}

int hooked_linkat(int olddirfd, const char *oldpath, int newdirfd,
                  const char *newpath, int flags) {
    const AtPath old_at = redirect_at_path(olddirfd, oldpath);
    const AtPath new_at = redirect_at_path(newdirfd, newpath);

    if (auto original = g_linkat.get()) {
        return original(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(),
                        flags);
    }
    return sys_linkat(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(), flags);
}

int hooked_symlink(const char *target, const char *linkpath) {
    std::string target_storage;
    std::string link_storage;
    const char *final_target = redirect_symlink_target(target, target_storage);
    const char *final_link = apply_redirect(linkpath, link_storage);

    if (auto original = g_symlink.get()) {
        return original(final_target, final_link);
    }
    return sys_symlink(final_target, final_link);
}

int hooked_symlinkat(const char *target, int newdirfd, const char *linkpath) {
    std::string target_storage;
    const char *final_target = redirect_symlink_target(target, target_storage);
    const AtPath link_at = redirect_at_path(newdirfd, linkpath);

    if (auto original = g_symlinkat.get()) {
        return original(final_target, link_at.dirfd, link_at.path());
    }
    return sys_symlinkat(final_target, link_at.dirfd, link_at.path());
}

ssize_t hooked_readlink(const char *pathname, char *buf, size_t bufsiz) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    ssize_t n;
    if (auto original = g_readlink.get()) {
        n = original(final_path, buf, bufsiz);
    } else {
        n = sys_readlink(final_path, buf, bufsiz);
    }
    return reverse_readlink_result(n, buf, bufsiz);
}

ssize_t hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    ssize_t n;
    if (auto original = g_readlinkat.get()) {
        n = original(at.dirfd, at.path(), buf, bufsiz);
    } else {
        n = sys_readlinkat(at.dirfd, at.path(), buf, bufsiz);
    }
    return reverse_readlink_result(n, buf, bufsiz);
}

ssize_t hooked_readlink_chk(const char *pathname, char *buf, size_t bufsiz,
                            size_t buflen) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    // buflen 是 FORTIFY 给的对象真实大小，bufsiz 是调用者想写的长度。bionic 的
    // __readlink_chk 在 bufsiz > buflen 时会 __fortify_fatal；这里至少不能写得
    // 超过 buflen，并且反向映射后的字符串长度必须以 buflen 为上限，否则会把
    // 调用者缓冲区写穿。
    const size_t limit = bufsiz < buflen ? bufsiz : buflen;

    ssize_t n;
    if (auto original = g_readlink_chk.get()) {
        n = original(final_path, buf, limit, buflen);
    } else {
        n = sys_readlink(final_path, buf, limit);
    }
    return reverse_readlink_result(n, buf, limit);
}

ssize_t hooked_readlinkat_chk(int dirfd, const char *pathname, char *buf,
                              size_t bufsiz, size_t buflen) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    const size_t limit = bufsiz < buflen ? bufsiz : buflen;

    ssize_t n;
    if (auto original = g_readlinkat_chk.get()) {
        n = original(at.dirfd, at.path(), buf, limit, buflen);
    } else {
        n = sys_readlinkat(at.dirfd, at.path(), buf, limit);
    }
    return reverse_readlink_result(n, buf, limit);
}

}  // namespace box::io
