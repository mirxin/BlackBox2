#include "common/containers.h"
#include "common/syscall_util.h"
#include "io/io.h"

// 路径直接进内核，没有 open/stat 可拦截，必须自己映射；不在热点路径，故用 box_buf_t。

// 伪设备名（none/tmpfs）不是路径：只映射绝对路径。
static const char *redirect_absolute_only(const char *path, box_buf_t *storage) {
    if (path == NULL || path[0] != '/') {
        return path;
    }
    return box_io_apply_redirect(path, storage);
}

int hooked_mount(const char *source, const char *target, const char *filesystem_type,
                 unsigned long flags, const void *data) {
    // C: 旧的 std::string 局部量换成 box_buf_t；出口前必须 box_buf_free（RAII 等价）。
    box_buf_t source_storage = BOX_BUF_INIT;
    const char *final_source = redirect_absolute_only(source, &source_storage);
    box_buf_t target_storage = BOX_BUF_INIT;
    const char *final_target = box_io_apply_redirect(target, &target_storage);

    box_io_mount_fn original = (box_io_mount_fn)box_hook_slot_get(&g_io_mount);
    int result;
    if (original != NULL) {
        result = original(final_source, final_target, filesystem_type, flags, data);
    } else {
        result = sys_mount(final_source, final_target, filesystem_type, flags, data);
    }
    box_buf_free(&source_storage);
    box_buf_free(&target_storage);
    return result;
}

int hooked_umount(const char *target) {
    box_buf_t storage = BOX_BUF_INIT;
    const char *final_target = box_io_apply_redirect(target, &storage);

    box_io_umount_fn original = (box_io_umount_fn)box_hook_slot_get(&g_io_umount);
    int result;
    if (original != NULL) {
        result = original(final_target);
    } else {
        result = sys_umount2(final_target, 0);
    }
    box_buf_free(&storage);
    return result;
}

int hooked_umount2(const char *target, int flags) {
    box_buf_t storage = BOX_BUF_INIT;
    const char *final_target = box_io_apply_redirect(target, &storage);

    box_io_umount2_fn original = (box_io_umount2_fn)box_hook_slot_get(&g_io_umount2);
    int result;
    if (original != NULL) {
        result = original(final_target, flags);
    } else {
        result = sys_umount2(final_target, flags);
    }
    box_buf_free(&storage);
    return result;
}

int hooked_chroot(const char *path) {
    box_buf_t storage = BOX_BUF_INIT;
    const char *final_path = box_io_apply_redirect(path, &storage);

    box_io_chroot_fn original = (box_io_chroot_fn)box_hook_slot_get(&g_io_chroot);
    int result;
    if (original != NULL) {
        result = original(final_path);
    } else {
        result = sys_chroot(final_path);
    }
    box_buf_free(&storage);
    return result;
}

int hooked_acct(const char *pathname) {
    box_buf_t storage = BOX_BUF_INIT;
    const char *final_path = box_io_apply_redirect(pathname, &storage);

    box_io_acct_fn original = (box_io_acct_fn)box_hook_slot_get(&g_io_acct);
    int result;
    if (original != NULL) {
        result = original(final_path);
    } else {
        result = sys_acct(final_path);
    }
    box_buf_free(&storage);
    return result;
}

int hooked_swapon(const char *path, int flags) {
    box_buf_t storage = BOX_BUF_INIT;
    const char *final_path = box_io_apply_redirect(path, &storage);

    box_io_swapon_fn original = (box_io_swapon_fn)box_hook_slot_get(&g_io_swapon);
    int result;
    if (original != NULL) {
        result = original(final_path, flags);
    } else {
        result = sys_swapon(final_path, flags);
    }
    box_buf_free(&storage);
    return result;
}

int hooked_swapoff(const char *path) {
    box_buf_t storage = BOX_BUF_INIT;
    const char *final_path = box_io_apply_redirect(path, &storage);

    box_io_swapoff_fn original = (box_io_swapoff_fn)box_hook_slot_get(&g_io_swapoff);
    int result;
    if (original != NULL) {
        result = original(final_path);
    } else {
        result = sys_swapoff(final_path);
    }
    box_buf_free(&storage);
    return result;
}

int hooked_quotactl(int cmd, const char *special, int id, char *addr) {
    box_buf_t storage = BOX_BUF_INIT;
    const char *final_special = redirect_absolute_only(special, &storage);

    box_io_quotactl_fn original = (box_io_quotactl_fn)box_hook_slot_get(&g_io_quotactl);
    int result;
    if (original != NULL) {
        result = original(cmd, final_special, id, addr);
    } else {
        result = sys_quotactl(cmd, final_special, id, addr);
    }
    box_buf_free(&storage);
    return result;
}
