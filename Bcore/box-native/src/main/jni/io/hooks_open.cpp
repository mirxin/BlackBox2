#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>

#include <atomic>

#include "io_hooks.h"
#include "io_state.h"
#include "open_filter.h"
#include "path_util.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {
namespace {

std::atomic<OpenPathFilter> g_open_path_filter{nullptr};

// 拿不到 freopen trampoline 时的降级实现。
//
// 旧实现直接 `return nullptr`，而 freopen 的调用方几乎从不检查返回值就往下用
// （`f = freopen(...); fputs(..., f)`），一次 hook 安装窗口就能变成空指针解引用。
// 这里用裸 syscall 复现核心语义：
//   - stream == nullptr：等价于 fopen；
//   - stream != nullptr：先冲刷旧流，再用 dup2 把 stream 的 fd 换成新文件。
// dup2 方案不会重建 FILE 的缓冲/编码状态，但 fd 已经被指向新文件，读写都落在
// 正确目标上；这比返回 nullptr 安全得多，而且只在 trampoline 缺失时才发生。
FILE *reopen_without_trampoline(const char *pathname, const char *mode, FILE *stream) {
    const int flags = open_flags_from_fopen_mode(mode);
    const int fd = sys_open(pathname, flags, 0666);
    if (fd < 0) {
        return nullptr;
    }

    if (stream == nullptr) {
        FILE *file = fdopen(fd, mode);
        if (file == nullptr) {
            close(fd);
        }
        return file;
    }

    // 旧流里可能还有未刷新的数据，先刷出去；失败不算致命，继续换 fd。
    fflush(stream);
    const int target = fileno(stream);
    if (target < 0) {
        close(fd);
        errno = EBADF;
        return nullptr;
    }
    if (target != fd) {
        if (dup2(fd, target) < 0) {
            const int error = errno;
            close(fd);
            errno = error;
            return nullptr;
        }
        close(fd);
    }
    clearerr(stream);
    return stream;
}

}  // namespace

void set_open_path_filter(OpenPathFilter filter) {
    g_open_path_filter.store(filter, std::memory_order_release);
}

const char *filter_open_path(const char *path, int flags) {
    OpenPathFilter filter = g_open_path_filter.load(std::memory_order_acquire);
    if (filter == nullptr || path == nullptr) {
        return path;
    }
    const char *replaced = filter(path, flags);
    return replaced != nullptr ? replaced : path;
}

// open/openat 是 posix_spawn 的 vfork 子进程里最常见的调用（POSIX_SPAWN_OPEN 文件
// 动作就是直接调 openat），那里**不能分配内存、不能取锁**：父进程的其它线程还活着，
// 时刻可能持有 malloc 的内部锁，子进程一旦等锁就永远不返回，exec 就此挂死。
// 所以 open 家族一律走零分配的 *_buf / *_into 版本。
int hooked_open(const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    const char *final_path = apply_redirect_buf(pathname);
    final_path = filter_open_path(final_path, flags);

    if (auto original = g_open.get()) {
        return original(final_path, flags, mode);
    }
    return sys_open(final_path, flags, mode);
}

int hooked_openat(int dirfd, const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *final_path = filter_open_path(at.path(), flags);

    if (auto original = g_openat.get()) {
        return original(at.dirfd, final_path, flags, mode);
    }
    return sys_openat(at.dirfd, final_path, flags, mode);
}

// FORTIFY 版本：<bits/fortify/fcntl.h> 在两参数 open/openat 时改调这两个符号，
// 不 hook 它们会让默认开启 FORTIFY 的 .so 完全绕过重定向。
int hooked_open_fortify(const char *pathname, int flags) {
    const char *final_path = apply_redirect_buf(pathname);
    final_path = filter_open_path(final_path, flags);

    if (auto original = g_open_fortify.get()) {
        return original(final_path, flags);
    }
    return sys_open(final_path, flags, 0);
}

int hooked_openat_fortify(int dirfd, const char *pathname, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);
    const char *final_path = filter_open_path(at.path(), flags);

    if (auto original = g_openat_fortify.get()) {
        return original(at.dirfd, final_path, flags);
    }
    return sys_openat(at.dirfd, final_path, flags, 0);
}

FILE *hooked_fopen(const char *pathname, const char *mode) {
    // mode 为 nullptr/空串时，旧实现会把 nullptr 直接交给 libc 的 fdopen，
    // 在 trampoline 缺失的窗口里就是一次空指针解引用。按 libc 对非法 mode 的
    // 处理方式返回 EINVAL。
    if (mode == nullptr || mode[0] == '\0') {
        errno = EINVAL;
        return nullptr;
    }
    const char *final_path = apply_redirect_buf(pathname);
    final_path = filter_open_path(final_path, open_flags_from_fopen_mode(mode));

    if (auto original = g_fopen.get()) {
        return original(final_path, mode);
    }

    // 降级路径：用 sys_open + fdopen 复现 fopen。
    const int fd = sys_open(final_path, open_flags_from_fopen_mode(mode), 0666);
    if (fd < 0) {
        return nullptr;
    }
    FILE *file = fdopen(fd, mode);
    if (file == nullptr) {
        close(fd);
    }
    return file;
}

FILE *hooked_freopen(const char *pathname, const char *mode, FILE *stream) {
    if (mode == nullptr || mode[0] == '\0') {
        errno = EINVAL;
        return nullptr;
    }
    // pathname 为 nullptr 表示只改 stream 的模式，不涉及路径。
    if (pathname == nullptr) {
        if (auto original = g_freopen.get()) {
            return original(nullptr, mode, stream);
        }
        // 没有 trampoline 时无法安全地切换已有 FILE 的打开模式，但至少不要
        // 把 stream 弄丢：调用方通常会继续使用原指针。按失败处理并给出错误码。
        errno = ENOSYS;
        return nullptr;
    }

    const char *final_path = apply_redirect_buf(pathname);
    final_path = filter_open_path(final_path, open_flags_from_fopen_mode(mode));

    if (auto original = g_freopen.get()) {
        return original(final_path, mode, stream);
    }
    return reopen_without_trampoline(final_path, mode, stream);
}

int hooked_creat(const char *pathname, mode_t mode) {
    const char *final_path = apply_redirect_buf(pathname);
    final_path = filter_open_path(final_path, O_CREAT | O_WRONLY | O_TRUNC);

    if (auto original = g_creat.get()) {
        return original(final_path, mode);
    }
    return sys_open(final_path, O_CREAT | O_WRONLY | O_TRUNC, mode);
}

}  // namespace box::io
