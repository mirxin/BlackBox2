#include "link_ancestry.h"

#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>

namespace box::link::ancestry
{
    namespace
    {

        // /proc/<pid>/stat 的格式是：
        //   pid (comm) state ppid pgrp ...
        // comm 里可以出现空格和括号（进程名是用户可控的），所以不能按空格切分 ——
        // 必须从最后一个 ')' 之后再解析。
        bool read_stat(int32_t pid, int32_t *parent)
        {
            char path[64];
            snprintf(path, sizeof(path), "/proc/%d/stat", pid);
            const int fd = open(path, O_RDONLY | O_CLOEXEC);
            if (fd < 0)
            {
                return false;
            }
            char buffer[512];
            const ssize_t size = read(fd, buffer, sizeof(buffer) - 1);
            close(fd);
            if (size <= 0)
            {
                return false;
            }
            buffer[size] = '\0';

            const char *close_paren = strrchr(buffer, ')');
            if (close_paren == nullptr || close_paren[1] != ' ')
            {
                return false;
            }
            const char *cursor = close_paren + 2; // 跳过 ") "
            if (*cursor == '\0')
            {
                return false;
            }
            // state 之后是空格 + ppid
            cursor += 1;
            if (*cursor != ' ')
            {
                return false;
            }
            ++cursor;
            if (parent != nullptr)
            {
                *parent = static_cast<int32_t>(strtol(cursor, nullptr, 10));
            }
            return true;
        }

    } // namespace

    int32_t parent_of(int32_t pid)
    {
        if (pid <= 0)
        {
            return -1;
        }
        int32_t parent = -1;
        if (!read_stat(pid, &parent))
        {
            return -1;
        }
        return parent;
    }

    bool find_ancestor(int32_t pid, Predicate predicate, void *context, int32_t *out_pid)
    {
        if (predicate == nullptr || pid <= 0)
        {
            return false;
        }
        int32_t current = pid;
        for (int depth = 0; depth < 32; ++depth)
        {
            const int32_t parent = parent_of(current);
            if (parent <= 1 || parent == current)
            {
                return false;
            }
            if (predicate(parent, context))
            {
                if (out_pid != nullptr)
                {
                    *out_pid = parent;
                }
                return true;
            }
            current = parent;
        }
        return false;
    }

} // namespace box::link::ancestry
