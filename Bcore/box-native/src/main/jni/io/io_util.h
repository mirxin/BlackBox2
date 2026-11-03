#ifndef BOX_IO_IO_UTIL_H
#define BOX_IO_IO_UTIL_H

#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "syscall_util.h"

namespace box::io {

// 把整数写成十进制到定长缓冲区，负数按 0 处理，总是以 '\0' 结尾。
inline void format_decimal(int value, char *out, size_t capacity) {
    if (out == nullptr || capacity == 0) {
        return;
    }
    if (value < 0) {
        value = 0;
    }
    char digits[16];
    size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value > 0 && count < sizeof(digits));

    size_t written = 0;
    while (count > 0 && written + 1 < capacity) {
        out[written++] = digits[--count];
    }
    out[written] = '\0';
}

// 取路径最后一段；nullptr 原样返回。
inline const char *base_name(const char *path) {
    if (path == nullptr) {
        return nullptr;
    }
    const char *slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

// 原地折叠 '//'、'.' 和 '..'，空绝对路径规范成 "/"。
//
// 必须原地：hook 可能跑在很小的线程栈上，不能再开 PATH_MAX 临时数组。写指针
// 始终不超过读指针，所以边读边写安全；区间重叠，拷贝用 memmove。
inline void normalize_path_in_place(char *path) {
    if (path == nullptr) {
        return;
    }
    const bool absolute = path[0] == '/';
    const size_t root_length = absolute ? 1 : 0;
    size_t out = root_length;

    const char *cursor = path;
    while (*cursor != '\0') {
        while (*cursor == '/') {
            ++cursor;
        }
        if (*cursor == '\0') {
            break;
        }
        const char *segment = cursor;
        while (*cursor != '\0' && *cursor != '/') {
            ++cursor;
        }
        const size_t length = static_cast<size_t>(cursor - segment);
        if (length == 1 && segment[0] == '.') {
            continue;
        }
        if (length == 2 && segment[0] == '.' && segment[1] == '.') {
            if (out > root_length) {
                --out;
                while (out > root_length && path[out - 1] != '/') {
                    --out;
                }
                if (out > root_length && path[out - 1] == '/') {
                    --out;
                }
            }
            continue;
        }
        if (out > root_length && path[out - 1] != '/') {
            path[out++] = '/';
        }
        memmove(path + out, segment, length);
        out += length;
    }

    if (out == 0 && absolute) {
        path[out++] = '/';
    }
    path[out] = '\0';
}

// 定长写入器：越界即置 ok=false，绝不写穿缓冲区。capacity 含结尾 '\0'。
struct FixedBuffer {
    char *buffer;
    size_t capacity;
    size_t length = 0;
    bool ok = true;

    FixedBuffer(char *target, size_t size) : buffer(target), capacity(size) {
        if (buffer != nullptr && capacity > 0) {
            buffer[0] = '\0';
        } else {
            ok = false;
        }
    }

    bool append(const char *text) {
        if (text == nullptr) {
            ok = false;
            return false;
        }
        return append(text, strlen(text));
    }

    bool append(const char *text, size_t count) {
        if (!ok || text == nullptr) {
            ok = false;
            return false;
        }
        if (length >= capacity || count >= capacity - length) {
            ok = false;
            return false;
        }
        memcpy(buffer + length, text, count);
        length += count;
        buffer[length] = '\0';
        return true;
    }

    bool append_char(char value) { return append(&value, 1); }

    bool append_decimal(int value) {
        char digits[16];
        format_decimal(value, digits, sizeof(digits));
        return append(digits);
    }
};

// 从 fd 的 offset 处读满 count 字节，EOF 或出错返回 false。
// 必须走裸 syscall：inline 配置下 libc 的 pread/pread64 是 crc 内存读 hook 的目标，
// execve 检查可执行文件的路径里不能重入它们。
inline bool pread_exact(int fd, void *buffer, size_t count, off_t offset) {
    char *out = static_cast<char *>(buffer);
    size_t done = 0;
    while (done < count) {
        const ssize_t n = sys_pread(fd, out + done, count - done,
                                    offset + static_cast<off_t>(done));
        if (n <= 0) {
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

}  // namespace box::io

#endif  // BOX_IO_IO_UTIL_H
