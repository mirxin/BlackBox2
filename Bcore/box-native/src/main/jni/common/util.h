#ifndef BOX_COMMON_UTIL_H
#define BOX_COMMON_UTIL_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
#include <unistd.h>

#include "common/syscall_util.h"

#ifdef __cplusplus
extern "C" {
#endif

// 格式化十进制到定长缓冲（负值按 0 处理）。
void box_util_format_decimal(int value, char *out, size_t capacity);

// basename（不修改入参）。
const char *box_util_base_name(const char *path);

// 原地折叠 "//"、"."、".."，空绝对路径规范成 "/"。
// hook 线程栈可能很小，不能另开缓冲；写指针不超读指针，搬迁用 memmove。
void box_util_normalize_path_in_place(char *path);

// 走裸 syscall：libc 的 pread 正是 crc 内存读 hook 的目标，检查可执行文件时不能重入。
bool box_util_pread_exact(int fd, void *buffer, size_t count, off_t offset);

// ---------------------------------------------------------------------------
// 定长追加缓冲。替代旧的 FixedBuffer 结构体：溢出后 ok 变 false 并停止写入，
// 调用方用它决定是否降级。
// ---------------------------------------------------------------------------
typedef struct box_fixed_buffer {
    char *buffer;
    size_t capacity;
    size_t length;
    bool ok;
} box_fixed_buffer_t;

// 构造（等价于旧的构造函数）。target 为空或 size == 0 时 ok 立即为 false。
void box_fixed_buffer_init(box_fixed_buffer_t *buf, char *target, size_t size);

bool box_fixed_buffer_append(box_fixed_buffer_t *buf, const char *text);
bool box_fixed_buffer_append_span(box_fixed_buffer_t *buf, const char *text, size_t count);
bool box_fixed_buffer_append_char(box_fixed_buffer_t *buf, char value);
bool box_fixed_buffer_append_decimal(box_fixed_buffer_t *buf, int value);

#ifdef __cplusplus
}
#endif

#endif  // BOX_COMMON_UTIL_H
