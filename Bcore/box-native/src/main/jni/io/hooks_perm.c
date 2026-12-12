#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "common/containers.h"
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

// 必须用 box_buf_t 版：realpath 逐组件调 lstat/readlink，会覆盖环形槽。
char *hooked_realpath(const char *path, char *resolved) {
    box_io_realpath_fn original = (box_io_realpath_fn)box_hook_slot_get(&g_io_realpath);
    if (original == NULL) {
        return box_io_fallback_realpath(path, resolved);
    }

    // C: 旧的 std::string storage 换成 box_buf_t（同样堆分配、可增长）。
    box_buf_t storage = BOX_BUF_INIT;
    const char *path_final = box_io_apply_redirect(path, &storage);

    char *result = original(path_final, resolved);
    if (result == NULL) {
        box_buf_free(&storage);
        return NULL;
    }

    // C: 旧的 thread_local char reversed[PATH_MAX] 换成 _Thread_local 静态对象。
    static _Thread_local char g_reversed[PATH_MAX];
    char *reversed = g_reversed;
    if (!box_io_reverse_redirect_into(result, reversed, sizeof(g_reversed))) {
        box_buf_free(&storage);
        return result;
    }

    if (resolved != NULL) {
        const size_t length = strnlen(reversed, PATH_MAX - 1);
        memcpy(resolved, reversed, length);
        resolved[length] = '\0';
        box_buf_free(&storage);
        return resolved;
    }

    char *duplicate = strdup(reversed);
    box_buf_free(&storage);
    if (duplicate == NULL) {
        return result;  // 内存不足时退回虚拟路径，不丢结果
    }
    free(result);
    return duplicate;
}
