#ifndef BOX_IO_PATH_UTIL_H
#define BOX_IO_PATH_UTIL_H

#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <string>
#include <sys/types.h>

namespace box::io {

// 把 dirfd + 相对路径拼成 guest 视角的绝对路径；失败返回 false 并置 errno。
// 全程只用裸 syscall 与反向重定向，不重入任何被 hook 的 libc 函数。
bool resolve_at_path_into(int dirfd, const char *pathname, char *out, size_t out_size);
std::string resolve_at_path(int dirfd, const char *pathname);

// open/openat 的 mode 只在 O_CREAT / O_TMPFILE 时存在；按可变参数提升用 int 读取。
inline mode_t take_open_mode(int flags, va_list args) {
    if (flags & (O_CREAT | O_TMPFILE)) {
        return static_cast<mode_t>(va_arg(args, int));
    }
    return 0;
}

// fopen 的 mode 字符串转 open flags，仅在拿不到原始 fopen 时使用。
int open_flags_from_fopen_mode(const char *mode);

// 无 trampoline 时 realpath 的降级实现：拼绝对路径并归一化，
// 不解析符号链接、不校验存在性。
char *fallback_realpath(const char *path, char *resolved);

}  // namespace box::io

#endif  // BOX_IO_PATH_UTIL_H
