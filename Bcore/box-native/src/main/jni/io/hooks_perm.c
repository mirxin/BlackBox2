#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/syscall_util.h"
#include "io/io.h"

int hooked_chmod(const char *pathname, mode_t mode) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_chmod_fn original = (box_io_chmod_fn)box_hook_slot_get(&g_io_chmod);
    if (original != NULL) {
        return original(path, mode);
    }
    return sys_chmod(path, mode);
}

int hooked_fchmod(int fd, mode_t mode) {
    box_io_fchmod_fn original = (box_io_fchmod_fn)box_hook_slot_get(&g_io_fchmod);
    if (original != NULL) {
        return original(fd, mode);
    }
    return sys_fchmod(fd, mode);
}

int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_fchmodat_fn original = (box_io_fchmodat_fn)box_hook_slot_get(&g_io_fchmodat);
    if (original != NULL) {
        return original(at.dirfd, path, mode, flags);
    }
    return sys_fchmodat(at.dirfd, path, mode, flags);
}

// realpath 逐组件调 lstat/readlink，会覆盖 io 层的环形槽，所以下面必须用
// box_io_apply_redirect_into() 写进本函数自己的 thread_local 缓冲，不能用
// box_io_apply_redirect_buf()。
char *hooked_realpath(const char *path, char *resolved) {
    box_io_realpath_fn original = (box_io_realpath_fn)box_hook_slot_get(&g_io_realpath);
    if (original == NULL) {
        return box_io_fallback_realpath(path, resolved);
    }

    // 不用 box_io_apply_redirect 的 box_buf_t：那是堆分配（每次 reset + append 都可能
    // realloc）。realpath 是 posix_spawn / exec 的动作链上的函数，也在 ART 的 dex 路径
    // 解析里被反复调用；在 hook 里 malloc 会拖住 ART 的 GC / uffd 线程（
    // `userfaultfd: MOVE ioctl seems unsupported: Connection timed out`），收益与代价
    // 完全不成比例。改用独立的 thread_local 定长缓冲：与 box_io_apply_redirect 内部
    // 的 g_mapped 是两块不同的内存，`original()` 期间本值不会被覆盖。
    static _Thread_local char g_mapped[PATH_MAX];
    const char *path_final = box_io_apply_redirect_into(path, g_mapped, sizeof(g_mapped));

    char *result = original(path_final, resolved);
    if (result == NULL) {
        return NULL;
    }

    // C: 旧的 thread_local char reversed[PATH_MAX] 换成 _Thread_local 静态对象。
    static _Thread_local char g_reversed[PATH_MAX];
    char *reversed = g_reversed;
    if (!box_io_reverse_redirect_into(result, reversed, sizeof(g_reversed))) {
        return result;
    }

    if (resolved != NULL) {
        const size_t length = strnlen(reversed, PATH_MAX - 1);
        memcpy(resolved, reversed, length);
        resolved[length] = '\0';
        return resolved;
    }

    char *duplicate = strdup(reversed);
    if (duplicate == NULL) {
        return result;  // 内存不足时退回虚拟路径，不丢结果
    }
    free(result);
    return duplicate;
}
