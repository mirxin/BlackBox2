#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 工作目录重定向。
//
// 只 hook 接收绝对路径的函数是不够的：进程 cwd 一旦停在真实目录，
// 所有相对路径都会由内核基于真实 cwd 解析，从而绕过虚拟化。
// 这里把 chdir 也映射进虚拟树，并把 getcwd 的结果反向映射回逻辑路径，
// 保证 “逻辑路径 -> 虚拟路径 -> 逻辑路径” 往返一致。
//
// ★ vfork 安全 ★
//   chdir 正是 ProcessBuilder / posix_spawn 的 vfork 子进程在 execve 之前调用的
//   最后一个函数（UNIXProcess 的 childProcess 里 `chdir(p->pdir)` 紧跟 JDK_execvpe）。
//   那个子进程与父进程的其它线程共享堆，所以这里和 execve hook 一样只允许
//   “栈缓冲区 + 裸 syscall”：不能 std::string、不能 malloc、不能取锁。
namespace box::io {
namespace {

// vfork 子进程里不碰 Dobby trampoline：trampoline 若重定位出错会把垃圾值写进
// TLS 的 errno 槽（这正是 error=943031040 的形态），裸 syscall 则没有这个风险。
char *raw_getcwd(char *buf, size_t size) {
    return sys_getcwd(buf, size);
}

// 把 getcwd 返回的内核路径还原成上层逻辑路径，并安全写回调用者缓冲区。
//   - buf != nullptr：结果写入调用者缓冲区，长度不足返回 ERANGE；
//   - buf == nullptr：原函数分配了缓冲区，返回值需要换成本函数分配的一份
//     （这条分支不可避免要分配，但调用方提供了缓存时全程零分配）。
char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == nullptr) {
        return nullptr;
    }

    char reversed[PATH_MAX];
    if (!reverse_redirect_into(raw, reversed, sizeof(reversed))) {
        return raw;
    }
    const char *logical = reversed;

    if (buf != nullptr) {
        const size_t length = strlen(logical);
        if (length >= size) {
            errno = ERANGE;
            return nullptr;
        }
        memcpy(buf, logical, length + 1);
        return buf;
    }

    char *duplicate = strdup(logical);
    if (duplicate == nullptr) {
        return raw;  // 内存不足时退回内核路径，至少不丢结果
    }
    free(raw);
    return duplicate;
}

}  // namespace

int hooked_chdir(const char *pathname) {
    if (pathname == nullptr) {
        return sys_chdir(pathname);
    }

    char mapped[PATH_MAX];
    const char *final_path =
        apply_redirect_into(pathname, mapped, sizeof(mapped));
    int result = sys_chdir(final_path);

    // 仅当虚拟目录尚未建立（ENOENT）时回退到原始路径；其它错误必须如实返回，
    // 否则会把 guest 的 chdir 落到宿主命名空间。
    if (result != 0 && errno == ENOENT && final_path != pathname) {
        result = sys_chdir(pathname);
    }
    return result;
}

char *hooked_getcwd(char *buf, size_t size) {
    return reverse_getcwd_result(raw_getcwd(buf, size), buf, size);
}

char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    // 按 __getcwd_chk 语义自己做一次长度检查，然后走同一套裸 syscall 实现。
    if (size > buflen) {
        errno = ERANGE;
        return nullptr;
    }
    return hooked_getcwd(buf, size);
}

}  // namespace box::io
