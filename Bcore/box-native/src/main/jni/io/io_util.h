#ifndef BOX_IO_IO_UTIL_H
#define BOX_IO_IO_UTIL_H

#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

namespace box::io {

// 十进制整数写入定长缓冲区（负数按 0 处理），总是以 '\0' 结尾。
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

// 原地规范化：折叠 '//'、'.' 和 '..'；空绝对路径规范化为 "/"。
inline void normalize_path_in_place(char *path) {
    if (path == nullptr) {
        return;
    }
    const bool absolute = path[0] == '/';
    const size_t root_length = absolute ? 1 : 0;
    char normalized[PATH_MAX];
    size_t out = 0;
    if (absolute) {
        normalized[out++] = '/';
    }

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
                while (out > root_length && normalized[out - 1] != '/') {
                    --out;
                }
                if (out > root_length && normalized[out - 1] == '/') {
                    --out;
                }
            }
            continue;
        }
        if (out + length + 2 > sizeof(normalized)) {
            path[0] = '\0';
            return;
        }
        if (out > 0 && normalized[out - 1] != '/') {
            normalized[out++] = '/';
        }
        memcpy(normalized + out, segment, length);
        out += length;
    }

    if (out == 0 && absolute) {
        normalized[out++] = '/';
    }
    normalized[out] = '\0';
    memcpy(path, normalized, out + 1);
}

// 栈上定长写入器：越界即失败，绝不写穿缓冲区。capacity 含结尾 '\0'。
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

// 从 fd 的指定偏移读满 count 字节；遇到 EOF/错误返回 false。
inline bool pread_exact(int fd, void *buffer, size_t count, off_t offset) {
    char *out = static_cast<char *>(buffer);
    size_t done = 0;
    while (done < count) {
        const ssize_t n = pread(fd, out + done, count - done,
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
