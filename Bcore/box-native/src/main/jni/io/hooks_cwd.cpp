#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// chdir 映射进虚拟树、getcwd 反向映射：cwd 停在真实目录时相对路径会绕过虚拟化。
// 两者都是 posix_spawn 的 vfork 文件动作，不能分配内存或取锁，故不走 trampoline。
namespace box::io {
namespace {

// buf 非空时写回调用者缓冲（不足返回 ERANGE）；为空时替换原函数分配的缓冲。
char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == nullptr) {
        return nullptr;
    }

    thread_local char reversed[PATH_MAX];
    if (!reverse_redirect_into(raw, reversed, sizeof(reversed))) {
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

int hooked_chdir(const char *pathname) {
    if (pathname == nullptr) {
        return sys_chdir(pathname);
    }

    const char *final_path = apply_redirect_buf(pathname);
    int result = sys_chdir(final_path);

    // 只有虚拟目录尚未建立（ENOENT）才回退原路径，其它错误如实返回。
    if (result != 0 && errno == ENOENT && final_path != pathname) {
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
        return nullptr;
    }
    return hooked_getcwd(buf, size);
}

}  // namespace box::io
