#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <string>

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
namespace box::io {
namespace {

char *raw_getcwd(char *buf, size_t size) {
    if (auto original = g_getcwd.get()) {
        return original(buf, size);
    }
    return sys_getcwd(buf, size);
}

// 把 getcwd 返回的内核路径还原成上层逻辑路径，并安全写回调用者缓冲区。
//   - buf != nullptr：结果写入调用者缓冲区，长度不足返回 ERANGE；
//   - buf == nullptr：原函数分配了缓冲区，返回值需要换成本函数分配的一份。
char *reverse_getcwd_result(char *raw, char *buf, size_t size) {
    if (raw == nullptr) {
        return nullptr;
    }

    std::string storage;
    const char *reversed = reverse_redirect(raw, storage);
    if (reversed == raw) {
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
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    auto original = g_chdir.get();
    int result = original != nullptr ? original(final_path) : sys_chdir(final_path);

    // 虚拟目录还没建立时回退到原始路径，避免把调用方直接打死。
    if (result != 0 && final_path != pathname) {
        result = original != nullptr ? original(pathname) : sys_chdir(pathname);
    }
    return result;
}

char *hooked_getcwd(char *buf, size_t size) {
    return reverse_getcwd_result(raw_getcwd(buf, size), buf, size);
}

char *hooked_getcwd_chk(char *buf, size_t size, size_t buflen) {
    if (auto original = g_getcwd_chk.get()) {
        return reverse_getcwd_result(original(buf, size, buflen), buf, size);
    }
    // 没有 FORTIFY 版本时按 __getcwd_chk 语义自己做一次长度检查。
    if (size > buflen) {
        errno = ERANGE;
        return nullptr;
    }
    return hooked_getcwd(buf, size);
}

}  // namespace box::io
