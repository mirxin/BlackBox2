#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "io_hooks.h"
#include "io_state.h"
#include "path_util.h"
#include "redirect.h"
#include "syscall_util.h"

namespace box::io {

int hooked_chmod(const char *pathname, mode_t mode) {
    const char *final_path = apply_redirect_buf(pathname);

    if (auto original = g_chmod.get()) {
        return original(final_path, mode);
    }
    return sys_chmod(final_path, mode);
}

int hooked_fchmod(int fd, mode_t mode) {
    // fd 已经与具体路径解耦，无需重定向。
    if (auto original = g_fchmod.get()) {
        return original(fd, mode);
    }
    return sys_fchmod(fd, mode);
}

int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    if (auto original = g_fchmodat.get()) {
        return original(at.dirfd, at.path(), mode, flags);
    }
    return sys_fchmodat(at.dirfd, at.path(), mode, flags);
}

// realpath 的返回值要做反向映射，否则会把虚拟根路径泄露给上层；
// 还原后的逻辑路径再次经过本模块时仍会映射回同一虚拟路径，往返一致。
char *hooked_realpath(const char *path, char *resolved) {
    auto original = g_realpath.get();
    if (original == nullptr) {
        return fallback_realpath(path, resolved);
    }

    // realpath 不能用 apply_redirect_buf：bionic 的 realpath 会逐路径组件调用
    // lstat/readlink，这些函数又被本模块 hook。外层若一直引用环形槽，内部调用
    // 足够多次后就会绕回同一槽并覆盖 final_path，原函数随后读到另一条路径。
    // realpath 不是 posix_spawn 的 vfork 文件动作，可以使用拥有独立生命周期的
    // std::string；这也是这里保留分配版本的原因。
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    char *result = original(final_path, resolved);
    if (result == nullptr) {
        return nullptr;
    }

    // 线程局部而不是栈上：realpath 在 so 加载与资源查找里很密，hook 线程栈可能
    // 很小（AGENTS_MEMORY §5.4）。这里只做纯字符串操作，不会递归回本函数。
    thread_local char reversed[PATH_MAX];
    if (!reverse_redirect_into(result, reversed, sizeof(reversed))) {
        return result;
    }

    if (resolved != nullptr) {
        // libc 契约要求调用方缓冲至少 PATH_MAX，reverse_redirect_into 已保证
        // 长度 < PATH_MAX；这里显式按长度拷贝，不再用不校验长度的 strcpy。
        const size_t length = strnlen(reversed, PATH_MAX - 1);
        memcpy(resolved, reversed, length);
        resolved[length] = '\0';
        return resolved;
    }

    char *duplicate = strdup(reversed);
    if (duplicate == nullptr) {
        return result;  // 内存不足时退回虚拟路径，不丢结果
    }
    free(result);
    return duplicate;
}

}  // namespace box::io
