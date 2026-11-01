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
// 只 hook 接收绝对路径的函数不够：cwd 一旦停在真实目录，所有相对路径都会由内核
// 基于真实 cwd 解析，绕过虚拟化。这里把 chdir 映射进虚拟树，并把 getcwd 的结果
// 反向映射回逻辑路径，保证“逻辑 -> 虚拟 -> 逻辑”往返一致。
//
// vfork 安全：chdir 是 ProcessBuilder/posix_spawn 的 vfork 子进程在 execve 前调用
// 的最后一个函数，与父进程其它线程共享堆。这里只允许“线程局部缓冲 + 裸 syscall”，
// 不能 std::string、不能 malloc、不能取锁；也不碰 Dobby trampoline——重定位出错
// 会把垃圾值写进 TLS 的 errno 槽（即 error=943031040 的形态）。
namespace box::io {
namespace {

// 把 getcwd 的内核路径还原成逻辑路径并写回调用者缓冲。
//   - buf != nullptr：写入调用者缓冲，长度不足返回 ERANGE；
//   - buf == nullptr：原函数分配了缓冲，返回值换成本函数分配的一份。
char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == nullptr) {
        return nullptr;
    }

    // 线程局部而不是栈上：getcwd 也会被 vfork 子进程路径调用，而 hook 线程栈可能
    // 只有几十 KB（AGENTS_MEMORY §5.4）。vfork 子进程与本调用线程共享 TLS，
    // 父进程在此期间被挂起，不存在并发写同一份缓冲。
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

    // chdir 是 posix_spawn 的 POSIX_SPAWN_CHDIR 文件动作，跑在 vfork 子进程里，
    // 那里不能分配内存。apply_redirect_buf 用的就是线程局部 + 裸 syscall。
    const char *final_path = apply_redirect_buf(pathname);
    int result = sys_chdir(final_path);

    // 只有虚拟目录尚未建立（ENOENT）时才回退到原始路径；其它错误必须如实返回，
    // 否则会把 guest 的 chdir 落进宿主命名空间。
    if (result != 0 && errno == ENOENT && final_path != pathname) {
        result = sys_chdir(pathname);
    }
    return result;
}

char *hooked_getcwd(char *buf, size_t size) {
    return reverse_getcwd_result(sys_getcwd(buf, size), buf, size);
}

char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    // 按 __getcwd_chk 语义先做长度检查，再走同一套裸 syscall 实现。
    if (size > buflen) {
        errno = ERANGE;
        return nullptr;
    }
    return hooked_getcwd(buf, size);
}

}  // namespace box::io
