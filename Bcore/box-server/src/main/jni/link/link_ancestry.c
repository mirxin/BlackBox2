#include "link_ancestry.h"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <stdio.h>
#include <stdlib.h>

// C: 旧实现的匿名 namespace 里只有 read_stat，C 里按 C_STYLE.md 第 3 节改成
//    static + snake_case。逻辑逐行保留（含从最后一个 ')' 之后再解析的原因）。

// /proc/<pid>/stat 的格式是：
//   pid (comm) state ppid pgrp ...
// comm 里可以出现空格和括号（进程名是用户可控的），所以不能按空格切分 ——
// 必须从最后一个 ')' 之后再解析。
static bool read_stat(int32_t pid, int32_t *parent) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    const int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;

    char buffer[512];
    const ssize_t size = read(fd, buffer, sizeof(buffer) - 1);
    close(fd);
    if (size <= 0) return false;
    buffer[size] = '\0';

    const char *close_paren = strrchr(buffer, ')');
    if (close_paren == NULL || close_paren[1] != ' ') return false;

    const char *cursor = close_paren + 2;  // 跳过 ") "
    if (*cursor == '\0') return false;

    cursor += 1;  // 跳过 state
    if (*cursor != ' ') return false;
    ++cursor;

    if (parent != NULL) *parent = (int32_t) strtol(cursor, NULL, 10);
    return true;
}

int32_t box_link_ancestry_parent_of(int32_t pid) {
    if (pid <= 0) return -1;
    int32_t parent = -1;
    if (!read_stat(pid, &parent)) return -1;
    return parent;
}

bool box_link_ancestry_find_ancestor(int32_t pid, box_link_ancestry_predicate_t predicate,
                                     void *context, int32_t *out_pid) {
    if (predicate == NULL || pid <= 0) return false;

    int32_t current = pid;
    for (int depth = 0; depth < 32; ++depth) {
        const int32_t parent = box_link_ancestry_parent_of(current);
        if (parent <= 1 || parent == current) return false;
        if (predicate(parent, context)) {
            if (out_pid != NULL) *out_pid = parent;
            return true;
        }
        current = parent;
    }
    return false;
}
