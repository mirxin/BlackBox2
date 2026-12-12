#include "common/syscall_util.h"
#include "io/io.h"

int hooked_unlink(const char *pathname) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_unlink_fn original = (box_io_unlink_fn)box_hook_slot_get(&g_io_unlink);
    if (original != NULL) {
        return original(path);
    }
    return sys_unlink(path);
}

int hooked_unlinkat(int dirfd, const char *pathname, int flags) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_unlinkat_fn original = (box_io_unlinkat_fn)box_hook_slot_get(&g_io_unlinkat);
    if (original != NULL) {
        return original(at.dirfd, path, flags);
    }
    return sys_unlinkat(at.dirfd, path, flags);
}

int hooked_remove(const char *pathname) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_unlink_fn original = (box_io_unlink_fn)box_hook_slot_get(&g_io_remove);
    if (original != NULL) {
        return original(path);
    }
    return sys_remove(path);
}

int hooked_rename(const char *oldpath, const char *newpath) {
    const char *old_final = box_io_apply_redirect_buf(oldpath);
    const char *new_final = box_io_apply_redirect_buf(newpath);

    box_io_rename_fn original = (box_io_rename_fn)box_hook_slot_get(&g_io_rename);
    if (original != NULL) {
        return original(old_final, new_final);
    }
    return sys_rename(old_final, new_final);
}

int hooked_renameat(int olddirfd, const char *oldpath, int newdirfd, const char *newpath) {
    const box_io_at_path_view_t old_at = box_io_redirect_at_path_buf(olddirfd, oldpath);
    const box_io_at_path_view_t new_at = box_io_redirect_at_path_buf(newdirfd, newpath);
    const char *old_final = box_io_at_path_view_path(&old_at);
    const char *new_final = box_io_at_path_view_path(&new_at);

    box_io_renameat_fn original = (box_io_renameat_fn)box_hook_slot_get(&g_io_renameat);
    if (original != NULL) {
        return original(old_at.dirfd, old_final, new_at.dirfd, new_final);
    }
    return sys_renameat(old_at.dirfd, old_final, new_at.dirfd, new_final);
}

int hooked_renameat2(int olddirfd, const char *oldpath, int newdirfd, const char *newpath,
                     unsigned int flags) {
    const box_io_at_path_view_t old_at = box_io_redirect_at_path_buf(olddirfd, oldpath);
    const box_io_at_path_view_t new_at = box_io_redirect_at_path_buf(newdirfd, newpath);
    const char *old_final = box_io_at_path_view_path(&old_at);
    const char *new_final = box_io_at_path_view_path(&new_at);

    box_io_renameat2_fn original = (box_io_renameat2_fn)box_hook_slot_get(&g_io_renameat2);
    if (original != NULL) {
        return original(old_at.dirfd, old_final, new_at.dirfd, new_final, flags);
    }
    return sys_renameat2(old_at.dirfd, old_final, new_at.dirfd, new_final, flags);
}

int hooked_mkdir(const char *pathname, mode_t mode) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_mkdir_fn original = (box_io_mkdir_fn)box_hook_slot_get(&g_io_mkdir);
    if (original != NULL) {
        return original(path, mode);
    }
    return sys_mkdir(path, mode);
}

int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_mkdirat_fn original = (box_io_mkdirat_fn)box_hook_slot_get(&g_io_mkdirat);
    if (original != NULL) {
        return original(at.dirfd, path, mode);
    }
    return sys_mkdirat(at.dirfd, path, mode);
}

int hooked_rmdir(const char *pathname) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_rmdir_fn original = (box_io_rmdir_fn)box_hook_slot_get(&g_io_rmdir);
    if (original != NULL) {
        return original(path);
    }
    return sys_rmdir(path);
}

int hooked_mknod(const char *pathname, mode_t mode, dev_t dev) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_mknod_fn original = (box_io_mknod_fn)box_hook_slot_get(&g_io_mknod);
    if (original != NULL) {
        return original(path, mode, dev);
    }
    return sys_mknod(path, mode, dev);
}

int hooked_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_mknodat_fn original = (box_io_mknodat_fn)box_hook_slot_get(&g_io_mknodat);
    if (original != NULL) {
        return original(at.dirfd, path, mode, dev);
    }
    return sys_mknodat(at.dirfd, path, mode, dev);
}

int hooked_mkfifo(const char *pathname, mode_t mode) {
    const char *path = box_io_apply_redirect_buf(pathname);

    box_io_mkfifo_fn original = (box_io_mkfifo_fn)box_hook_slot_get(&g_io_mkfifo);
    if (original != NULL) {
        return original(path, mode);
    }
    return sys_mkfifo(path, mode);
}

int hooked_mkfifoat(int dirfd, const char *pathname, mode_t mode) {
    const box_io_at_path_view_t at = box_io_redirect_at_path_buf(dirfd, pathname);
    const char *path = box_io_at_path_view_path(&at);

    box_io_mkfifoat_fn original = (box_io_mkfifoat_fn)box_hook_slot_get(&g_io_mkfifoat);
    if (original != NULL) {
        return original(at.dirfd, path, mode);
    }
    return sys_mkfifoat(at.dirfd, path, mode);
}
