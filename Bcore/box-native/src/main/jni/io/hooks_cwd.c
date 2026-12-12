#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

// cwd 停在真实目录会让相对路径绕过虚拟化，故 chdir 正向、getcwd 反向；两者都是
// posix_spawn 的 vfork 动作，不分配不加锁。

// buf 非空写回调用者缓冲（不足 ERANGE），为空则替换内核分配的那块。
static char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == NULL) {
        return NULL;
    }

    // C: 旧的 thread_local char reversed[PATH_MAX] 换成 _Thread_local 静态对象。
    static _Thread_local char g_reversed[PATH_MAX];
    char *reversed = g_reversed;
    if (!box_io_reverse_redirect_into(raw, reversed, sizeof(g_reversed))) {
        return raw;
    }

    if (buf != NULL) {
        const size_t length = strlen(reversed);
        if (length >= size) {
            errno = ERANGE;
            return NULL;
        }
        memcpy(buf, reversed, length + 1);
        return buf;
    }

    char *duplicate = strdup(reversed);
    if (duplicate == NULL) {
        return raw;  // 内存不足时退回内核路径，不丢结果
    }
    free(raw);
    return duplicate;
}

int hooked_chdir(const char *pathname) {
    if (pathname == NULL) {
        return sys_chdir(pathname);
    }

    const char *path = box_io_apply_redirect_buf(pathname);
    int result = sys_chdir(path);

    // 映射后的目录可能不存在（guest 只建了虚拟路径），退回原路径重试。
    if (result != 0 && errno == ENOENT && path != pathname) {
        result = sys_chdir(pathname);
    }
    return result;
}

char *hooked_getcwd(char *buf, size_t size) {
    return reverse_getcwd_result(sys_getcwd(buf, size), buf, size);
}

char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    if (size > buflen) {
        errno = ERANGE;
        return NULL;
    }
    return hooked_getcwd(buf, size);
}
