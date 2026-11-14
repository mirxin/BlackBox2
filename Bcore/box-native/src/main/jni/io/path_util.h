#ifndef BOX_IO_PATH_UTIL_H
#define BOX_IO_PATH_UTIL_H

#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <string>
#include <sys/types.h>

namespace box::io {

// dirfd + 相对路径 → guest 视角绝对路径。全程只用裸 syscall 与反向重定向，不重入 libc。
bool resolve_at_path_into(int dirfd, const char *pathname, char *out, size_t out_size);
std::string resolve_at_path(int dirfd, const char *pathname);

inline mode_t take_open_mode(int flags, va_list args) {
    if (flags & (O_CREAT | O_TMPFILE)) {
        return static_cast<mode_t>(va_arg(args, int));
    }
    return 0;
}

int open_flags_from_fopen_mode(const char *mode);

// 无 trampoline 时的 realpath：拼绝对路径并归一化，不解析符号链接、不校验存在性。
char *fallback_realpath(const char *path, char *resolved);

}  // namespace box::io

#endif  // BOX_IO_PATH_UTIL_H
