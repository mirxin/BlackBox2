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

void box_util_format_decimal(int value, char *out, size_t capacity);

const char *box_util_base_name(const char *path);

void box_util_normalize_path_in_place(char *path);

bool box_util_path_has_parent_segment(const char *path);

bool box_util_pread_exact(int fd, void *buffer, size_t count, off_t offset);

typedef struct box_fixed_buffer {
    char *buffer;
    size_t capacity;
    size_t length;
    bool ok;
} box_fixed_buffer_t;

void box_fixed_buffer_init(box_fixed_buffer_t *buf, char *target, size_t size);

bool box_fixed_buffer_append(box_fixed_buffer_t *buf, const char *text);
bool box_fixed_buffer_append_span(box_fixed_buffer_t *buf, const char *text, size_t count);
bool box_fixed_buffer_append_char(box_fixed_buffer_t *buf, char value);
bool box_fixed_buffer_append_decimal(box_fixed_buffer_t *buf, int value);

#ifdef __cplusplus
}
#endif

#endif
