#include <limits.h>
#include <string.h>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"
#include "view_filter.h"

// 链接与 readlink。
// symlink 的绝对目标也映射进虚拟树，否则内核解析符号链接时会跳到真实路径；
// readlink 结果做反向映射，让上层看到逻辑路径。
namespace box::io {
namespace {

// 绝对目标才映射；相对目标由内核按链接所在目录解析，不该改。
const char *redirect_symlink_target_buf(const char *target) {
    if (target == nullptr || target[0] != '/') {
        return target;
    }
    return apply_redirect_buf(target);
}

// 把 readlink 写入 buf 的结果反向映射，返回新长度（按 bionic 语义截断不补 NUL）。
// 用线程局部缓冲而不是栈数组：readlink 在每次 so 加载都会走到，而 hook 线程栈可能很小。
ssize_t reverse_readlink_result(ssize_t n, char *buf, size_t bufsiz) {
    if (n <= 0 || buf == nullptr || static_cast<size_t>(n) >= PATH_MAX ||
        bufsiz == 0) {
        return n;
    }

    thread_local char target[PATH_MAX];
    thread_local char reversed[PATH_MAX];
    memcpy(target, buf, static_cast<size_t>(n));
    target[n] = '\0';

    // 先问视图过滤器：crc 把模块的只读 open 换成镜像文件之后，
    // readlink("/proc/self/fd/<n>") 会读到镜像路径（.art_cache_<pid>_<idx>.bin），
    // 这是“这个 fd 不是它自称的那个文件”的最直接证据。过滤器把这类结果改回
    // 真实模块路径，之后就与路径身份一致了。
    const char *view = filter_path_view(target);
    if (view != nullptr) {
        const size_t view_length = strlen(view);
        const size_t view_copied = view_length > bufsiz ? bufsiz : view_length;
        memcpy(buf, view, view_copied);
        return static_cast<ssize_t>(view_copied);
    }

    if (!reverse_redirect_into(target, reversed, sizeof(reversed))) {
        return n;
    }

    const size_t length = strlen(reversed);
    const size_t copied = length > bufsiz ? bufsiz : length;
    memcpy(buf, reversed, copied);
    return static_cast<ssize_t>(copied);
}

}  // namespace

int hooked_link(const char *oldpath, const char *newpath) {
    // 每次 apply_redirect_buf 各占一个环形槽，两个路径互不覆盖。
    const char *old_final = apply_redirect_buf(oldpath);
    const char *new_final = apply_redirect_buf(newpath);
    return dispatch(pick_original(g_link), sys_link, old_final, new_final);
}

int hooked_linkat(int olddirfd, const char *oldpath, int newdirfd,
                  const char *newpath, int flags) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);
    return dispatch(pick_original(g_linkat), sys_linkat, old_at.dirfd, old_at.path(),
                    new_at.dirfd, new_at.path(), flags);
}

int hooked_symlink(const char *target, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const char *final_link = apply_redirect_buf(linkpath);
    return dispatch(pick_original(g_symlink), sys_symlink, final_target, final_link);
}

int hooked_symlinkat(const char *target, int newdirfd, const char *linkpath) {
    const char *final_target = redirect_symlink_target_buf(target);
    const AtPathView link_at = redirect_at_path_buf(newdirfd, linkpath);
    return dispatch(pick_original(g_symlinkat), sys_symlinkat, final_target,
                    link_at.dirfd, link_at.path());
}

ssize_t hooked_readlink(const char *pathname, char *buf, size_t bufsiz) {
    const char *final_path = apply_redirect_buf(pathname);
    const ssize_t n = dispatch(pick_original(g_readlink), sys_readlink, final_path, buf,
                               bufsiz);
    return reverse_readlink_result(n, buf, bufsiz);
}

ssize_t hooked_readlinkat(int dirfd, const char *pathname, char *buf, size_t bufsiz) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const ssize_t n = dispatch(pick_original(g_readlinkat), sys_readlinkat, at.dirfd,
                               at.path(), buf, bufsiz);
    return reverse_readlink_result(n, buf, bufsiz);
}

// FORTIFY 版本：buflen 是对象真实大小，取它与 bufsiz 的较小值作为写入上限，
// 否则反向映射后的字符串会把调用者缓冲区写穿。
ssize_t hooked_readlink_chk(const char *pathname, char *buf, size_t bufsiz,
                            size_t buflen) {
    const char *final_path = apply_redirect_buf(pathname);
    const size_t limit = bufsiz < buflen ? bufsiz : buflen;

    ssize_t n;
    if (auto original = pick_original(g_readlink_chk)) {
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
    if (auto original = pick_original(g_readlinkat_chk)) {
        n = original(at.dirfd, at.path(), buf, limit, buflen);
    } else {
        n = sys_readlinkat(at.dirfd, at.path(), buf, limit);
    }
    return reverse_readlink_result(n, buf, limit);
}

}  // namespace box::io
