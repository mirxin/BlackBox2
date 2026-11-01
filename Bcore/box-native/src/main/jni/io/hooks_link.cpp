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

    // 线程局部而不是栈上：readlink 在每个 so 加载、每个 /proc 查询里都会走到，
    // 而 hook 线程栈可能很小（AGENTS_MEMORY §5.4）。这里只用纯字符串操作，
    // 不会递归回本函数。
    thread_local char target[PATH_MAX];
    thread_local char reversed[PATH_MAX];
    memcpy(target, buf, static_cast<size_t>(n));
    target[n] = '\0';

    if (!reverse_redirect_into(target, reversed, sizeof(reversed))) {
        return n;
    }

    const size_t length = strlen(reversed);
    if (length >= PATH_MAX) {
        return n;
    }
    // bionic 的语义是截断但不补 NUL、不置 errno，这里保持一致。
    const size_t copied = length > bufsiz ? bufsiz : length;
    memcpy(buf, reversed, copied);
    return static_cast<ssize_t>(copied);
}

const char *redirect_symlink_target_buf(const char *target) {
    // 相对目标的语义是“相对链接所在目录”，内核会自己处理，不需要也不该映射。
    if (target == nullptr || target[0] != '/') {
        return target;
    }
    return apply_redirect_buf(target);
}

}  // namespace

int hooked_link(const char *oldpath, const char *newpath) {
    // 两个路径各占一个环形槽位（见 apply_redirect_buf），互不覆盖。
    const char *old_final = apply_redirect_buf(oldpath);
    const char *new_final = apply_redirect_buf(newpath);

    if (auto original = g_link.get()) {
        return original(old_final, new_final);
    }
    return sys_link(old_final, new_final);
}

int hooked_linkat(int olddirfd, const char *oldpath, int newdirfd,
                  const char *newpath, int flags) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);

    if (auto original = g_linkat.get()) {
        return original(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(),
                        flags);
    }
    return sys_linkat(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(), flags);
}

int hooked_symlink(const char *target, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const char *final_link = apply_redirect_buf(linkpath);

    if (auto original = g_symlink.get()) {
        return original(final_target, final_link);
    }
    return sys_symlink(final_target, final_link);
}

int hooked_symlinkat(const char *target, int newdirfd, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const AtPathView link_at = redirect_at_path_buf(newdirfd, linkpath);

    if (auto original = g_symlinkat.get()) {
        return original(final_target, link_at.dirfd, link_at.path());
    }
    return sys_symlinkat(final_target, link_at.dirfd, link_at.path());
}

ssize_t hooked_readlink(const char *pathname, char *buf, size_t bufsiz) {
    const char *final_path = apply_redirect_buf(pathname);

    ssize_t n;
    if (auto original = g_readlink.get()) {
        n = original(final_path, buf, bufsiz);
    } else {
        n = sys_readlink(final_path, buf, bufsiz);
    }
    return reverse_readlink_result(n, buf, bufsiz);
}

ssize_t hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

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
    const char *final_path = apply_redirect_buf(pathname);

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
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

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
