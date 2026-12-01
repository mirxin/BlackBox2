#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

// cwd 停在真实目录会让相对路径绕过虚拟化，故 chdir 正向、getcwd 反向；两者都是 posix_spawn 的 vfork 动作，不分配不加锁。
namespace box {
namespace {

// buf 非空写回调用者缓冲（不足 ERANGE），为空则替换内核分配的那块。
char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == nullptr) {
        return nullptr;
    }

    thread_local char reversed[PATH_MAX];
    if (!Io::reverse_redirect_into(raw, reversed, sizeof(reversed))) {
        return raw;
    }

    if (buf != nullptr) {
        const size_t length = strlen(reversed);
        if (length >= size) {
            errno = ERANGE;
            return nullptr;
        }
        memcpy(buf, reversed, length + 1);
        return buf;
    }

    char *duplicate = strdup(reversed);
    if (duplicate == nullptr) {
        return raw;  // 内存不足时退回内核路径，不丢结果
    }
    free(raw);
    return duplicate;
}

}  // namespace

int Io::hooked_chdir(const char *pathname) {
    if (pathname == nullptr) {
        return sys_chdir(pathname);
    }

    const char *path = apply_redirect_buf(pathname);
    int result = sys_chdir(path);

    // 映射后的目录可能不存在（guest 只建了虚拟路径），退回原路径重试。
    if (result != 0 && errno == ENOENT && path != pathname) {
        result = sys_chdir(pathname);
    }
    return result;
}

char *Io::hooked_getcwd(char *buf, size_t size) {
    return reverse_getcwd_result(sys_getcwd(buf, size), buf, size);
}

char *Io::hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    if (size > buflen) {
        errno = ERANGE;
        return nullptr;
    }
    return hooked_getcwd(buf, size);
}

}  // namespace box
