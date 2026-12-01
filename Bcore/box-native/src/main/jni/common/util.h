#ifndef BOX_COMMON_UTIL_H
#define BOX_COMMON_UTIL_H

#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "syscall_util.h"

namespace box {

class Util {
public:
    static void format_decimal(int value, char *out, size_t capacity) {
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

    static const char *base_name(const char *path) {
        if (path == nullptr) {
            return nullptr;
        }
        const char *slash = strrchr(path, '/');
        return slash != nullptr ? slash + 1 : path;
    }

    // 原地折叠 "//"、"."、".."，空绝对路径规范成 "/"。
    // hook 线程栈可能很小，不能另开缓冲；写指针不超读指针，搬迁用 memmove。
    static void normalize_path_in_place(char *path) {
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

    // 走裸 syscall：libc 的 pread 正是 crc 内存读 hook 的目标，检查可执行文件时不能重入。
    static bool pread_exact(int fd, void *buffer, size_t count, off_t offset) {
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
};

// 定长追加缓冲。溢出后 ok 变 false 并停止写入，调用方用它决定是否降级。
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
        Util::format_decimal(value, digits, sizeof(digits));
        return append(digits);
    }
};

}  // namespace box

#endif  // BOX_COMMON_UTIL_H
