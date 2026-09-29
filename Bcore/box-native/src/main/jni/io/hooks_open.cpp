#include <fcntl.h>
#include <stdarg.h>
#include <unistd.h>

#include "io_hooks.h"
#include "io_state.h"
#include "path_util.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_open(const char *pathname, int flags, ...) {
    va_list args;
    va_start(args, flags);
    const mode_t mode = take_open_mode(flags, args);
    va_end(args);

    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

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

    if (auto original = g_openat.get()) {
        return original(at.dirfd, at.path(), flags, mode);
    }
    return sys_openat(at.dirfd, at.path(), flags, mode);
}

FILE *hooked_fopen(const char *pathname, const char *mode) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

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

}  // namespace box::io
