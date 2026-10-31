#ifndef BOX_IO_PATH_UTIL_H
#define BOX_IO_PATH_UTIL_H

#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <string>
#include <sys/types.h>

namespace box::io {

// 归一化路径：合并重复 '/'，展开 "." 与 ".."，保留是否绝对路径。
std::string normalize_path(const std::string &raw);

// 把 dirfd + 相对路径拼成 guest 视角的绝对路径；失败返回 false。
// 全程使用裸 syscall 与反向重定向，不重入任何被 hook 的 libc 函数。
bool resolve_at_path_into(int dirfd, const char *pathname, char *out,
                          size_t out_size);
std::string resolve_at_path(int dirfd, const char *pathname);

// open/openat 的可变参数 mode 只在 O_CREAT / O_TMPFILE 时存在。
// 使用与可变参数提升匹配的 int 读取，再转成 mode_t。
inline mode_t take_open_mode(int flags, va_list args) {
    if (flags & (O_CREAT | O_TMPFILE)) {
        return static_cast<mode_t>(va_arg(args, int));
    }
    return 0;
}

// fopen 的 mode 字符串转 open flags，仅在拿不到原始 fopen 时作为降级路径使用。
int open_flags_from_fopen_mode(const char *mode);

// 无 trampoline 时 realpath 的降级实现：拼接绝对路径并归一化，
// 不解析符号链接、不校验存在性。仅用于初始化窗口，避免返回空指针。
char *fallback_realpath(const char *path, char *resolved);

}  // namespace box::io

#endif  // BOX_IO_PATH_UTIL_H
