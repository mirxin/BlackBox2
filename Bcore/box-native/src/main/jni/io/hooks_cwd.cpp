#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 工作目录重定向：cwd 停在真实目录时，相对路径会由内核基于真实 cwd 解析而绕过
// 虚拟化，因此 chdir 映射进虚拟树，getcwd 结果反向映射回逻辑路径。
//
// 两个函数都不走 trampoline：chdir/getcwd 是 posix_spawn 的 vfork 文件动作，
// 那里不能分配内存、不能取锁。
namespace box::io {
namespace {

// 把 getcwd 得到的内核路径还原成逻辑路径。
//   buf != nullptr：写回调用者缓冲，长度不足返回 ERANGE；
//   buf == nullptr：原函数分配过缓冲，换成本函数分配的一份。
char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == nullptr) {
        return nullptr;
    }

    // 线程局部而不是栈上：hook 线程栈可能只有几十 KB。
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

    // 只有虚拟目录尚未建立（ENOENT）才回退原始路径，其它错误如实返回。
    if (result != 0 && errno == ENOENT && final_path != pathname) {
        result = sys_chdir(pathname);
    }
    return result;
}

char *hooked_getcwd(char *buf, size_t size) {
    return reverse_getcwd_result(sys_getcwd(buf, size), buf, size);
}

// __getcwd_chk 语义：size 超过对象真实大小 buflen 视为越界。
char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    if (size > buflen) {
        errno = ERANGE;
        return nullptr;
    }
    return hooked_getcwd(buf, size);
}

}  // namespace box::io
