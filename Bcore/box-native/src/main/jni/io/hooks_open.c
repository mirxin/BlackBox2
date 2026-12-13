#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "io/io.h"

static bool valid_mode(const char *mode) {
    if (mode != NULL && mode[0] != '\0') {
        return true;
    }
    errno = EINVAL;
    return false;
}

// 交出 fd 前把 fdsan 属主表里这一格清成 unowned。
//
// 内核刚分给我们的 fd 号在用户态 tag 表里可能还挂着上一个属主（Parcel / 某个
// unique_fd 之类）：它们用裸 syscall 关闭、或经 dup2/dup3 覆盖时，bionic 都不清表。
// 任何拿到「新 fd」的代码都假定它是 unowned —— libbase 的 unique_fd::reset、
// unwindstack 的 ReadFileToString 都以 expected_tag=0 调
// android_fdsan_close_with_tag，撞上陈旧 tag 就 fdsan_error 直接 abort，崩点跟真正
// 写坏表的地方毫无关系。这里在交还 fd 的必经之路上就地抹平。
static int adopt_fd(int fd) {
    if (fd >= 0) {
        sys_fd_forget_owner(fd);
    }
    return fd;
}

// 无 trampoline 时用裸 syscall 复现：调用方几乎不检查 FILE* 是否可用。
static FILE *reopen_without_trampoline(const char *pathname, const char *mode, FILE *stream) {
    const int fd = sys_open(pathname, box_io_open_flags_from_fopen_mode(mode), 0666);
    if (fd < 0) {
        return NULL;
    }
    if (stream == NULL) {
        FILE *file = fdopen(fd, mode);
        if (file == NULL) {
            sys_close(fd);
        }
        return file;
    }

    fflush(stream);
    const int target = fileno(stream);
    if (target < 0) {
        sys_close(fd);
        errno = EBADF;
        return NULL;
    }
    if (target != fd) {
        // 走 sys_dup2 而不是 dup2：bionic 的 dup2/dup3 只维护 fdtrack，不碰 fdsan 的
        // 属主表。target 是调用方 FILE* 自带的 fd 号，那一格可能还挂着 Parcel 之类
        // 的 tag，覆盖后原属主再 close 同一号就会撞车。
        if (sys_dup2(fd, target) < 0) {
            const int error = errno;
            sys_close(fd);
            errno = error;
            return NULL;
        }
        sys_close(fd);
    }
    clearerr(stream);
    return stream;
}

// 常在 vfork 子进程里出现：零分配、零加锁。
//
// C: 旧的 `Hook::slot_get2(...) reinterpret_cast<OpenFunc>` 换成 C 的两步：
//    box_hook_slot_get2() 返回 void*，再强转成函数指针 typedef。
int hooked_open(const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = box_io_take_open_mode(flags, args);
    va_end(args);

    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_open_fn original =
            (box_io_open_fn)box_hook_slot_get2(&g_io_open, &g_io_open64);
    if (original != NULL) {
        return adopt_fd(original(path, flags, mode));
    }
    return sys_open(path, flags, mode);
}

int hooked_openat(int dirfd, const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = box_io_take_open_mode(flags, args);
    va_end(args);

    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_filter_open_path(box_io_at_path_view_path(&at), flags);

    box_io_openat_fn original =
            (box_io_openat_fn)box_hook_slot_get2(&g_io_openat, &g_io_openat64);
    if (original != NULL) {
        return adopt_fd(original(at.dirfd, path, flags, mode));
    }
    return sys_openat(at.dirfd, path, flags, mode);
}

// FORTIFY 两参版：不 hook 会被 <bits/fortify/fcntl.h> 绕过重定向。
int hooked_open_fortify(const char *pathname, int flags) {
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_open_fortify_fn original =
            (box_io_open_fortify_fn)box_hook_slot_get(&g_io_open_fortify);
    if (original != NULL) {
        return adopt_fd(original(path, flags));
    }
    return sys_open(path, flags, 0);
}

int hooked_openat_fortify(int dirfd, const char *pathname, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_filter_open_path(box_io_at_path_view_path(&at), flags);

    box_io_openat_fortify_fn original =
            (box_io_openat_fortify_fn)box_hook_slot_get(&g_io_openat_fortify);
    if (original != NULL) {
        return adopt_fd(original(at.dirfd, path, flags));
    }
    return sys_openat(at.dirfd, path, flags, 0);
}

FILE *hooked_fopen(const char *pathname, const char *mode) {
    if (!valid_mode(mode)) {
        return NULL;
    }
    const int flags = box_io_open_flags_from_fopen_mode(mode);
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_fopen_fn original = (box_io_fopen_fn)box_hook_slot_get2(&g_io_fopen, &g_io_fopen64);
    if (original != NULL) {
        return original(path, mode);
    }

    const int fd = sys_open(path, flags, 0666);
    if (fd < 0) {
        return NULL;
    }
    FILE *file = fdopen(fd, mode);
    if (file == NULL) {
        sys_close(fd);
    }
    return file;
}

FILE *hooked_freopen(const char *pathname, const char *mode, FILE *stream) {
    if (!valid_mode(mode)) {
        return NULL;
    }
    box_io_freopen_fn original =
            (box_io_freopen_fn)box_hook_slot_get2(&g_io_freopen, &g_io_freopen64);
    if (pathname == NULL) {
        if (original != NULL) {
            return original(NULL, mode, stream);
        }
        errno = ENOSYS;
        return NULL;
    }

    const int flags = box_io_open_flags_from_fopen_mode(mode);
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);
    if (original != NULL) {
        return original(path, mode, stream);
    }
    return reopen_without_trampoline(path, mode, stream);
}

int hooked_creat(const char *pathname, mode_t mode) {
    const int flags = O_CREAT | O_WRONLY | O_TRUNC;
    const char *path = box_io_filter_open_path(box_io_apply_redirect_buf(pathname), flags);

    box_io_creat_fn original = (box_io_creat_fn)box_hook_slot_get2(&g_io_creat, &g_io_creat64);
    if (original != NULL) {
        return adopt_fd(original(path, mode));
    }
    return sys_open(path, flags, mode);
}
