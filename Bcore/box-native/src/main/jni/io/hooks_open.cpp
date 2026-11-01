#include <fcntl.h>
#include <stdarg.h>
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

int hooked_open(const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);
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

    const AtPath at = redirect_at_path(dirfd, pathname);
    const char *final_path = filter_open_path(at.path(), flags);

    if (auto original = g_openat.get()) {
        return original(at.dirfd, final_path, flags, mode);
    }
    return sys_openat(at.dirfd, final_path, flags, mode);
}

// FORTIFY 版本：<bits/fortify/fcntl.h> 在两参数 open/openat 时改调这两个符号，
// 不 hook 它们会让默认开启 FORTIFY 的 .so 完全绕过重定向。
int hooked_open_fortify(const char *pathname, int flags) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);
    final_path = filter_open_path(final_path, flags);

    if (auto original = g_open_fortify.get()) {
        return original(final_path, flags);
    }
    return sys_open(final_path, flags, 0);
}

int hooked_openat_fortify(int dirfd, const char *pathname, int flags) {
    const AtPath at = redirect_at_path(dirfd, pathname);
    const char *final_path = filter_open_path(at.path(), flags);

    if (auto original = g_openat_fortify.get()) {
        return original(at.dirfd, final_path, flags);
    }
    return sys_openat(at.dirfd, final_path, flags, 0);
}

FILE *hooked_fopen(const char *pathname, const char *mode) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);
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
    // pathname 为 nullptr 表示只改 stream 的模式，不涉及路径。
    if (pathname == nullptr) {
        if (auto original = g_freopen.get()) {
            return original(nullptr, mode, stream);
        }
        return nullptr;
    }

    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);
    final_path = filter_open_path(final_path, open_flags_from_fopen_mode(mode));

    if (auto original = g_freopen.get()) {
        return original(final_path, mode, stream);
    }
    return nullptr;
}

int hooked_creat(const char *pathname, mode_t mode) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);
    final_path = filter_open_path(final_path, O_CREAT | O_WRONLY | O_TRUNC);

    if (auto original = g_creat.get()) {
        return original(final_path, mode);
    }
    return sys_open(final_path, O_CREAT | O_WRONLY | O_TRUNC, mode);
}

}  // namespace box::io
