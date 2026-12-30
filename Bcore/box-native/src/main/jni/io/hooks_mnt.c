/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
#include <errno.h>

#include "common/containers.h"
#include "common/syscall_util.h"
#include "io/io.h"

static const char *redirect_absolute_only(const char *path, box_buf_t *storage) {
    if (path == NULL || path[0] != '/') {
        return path;
    }
    return box_io_apply_redirect(path, storage);
}

int hooked_mount(const char *source, const char *target, const char *filesystem_type,
                 unsigned long flags, const void *data) {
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
    const int saved_errno = errno;
    box_buf_free(&source_storage);
    box_buf_free(&target_storage);
    errno = saved_errno;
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
    const int saved_errno = errno;
    box_buf_free(&storage);
    errno = saved_errno;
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
    const int saved_errno = errno;
    box_buf_free(&storage);
    errno = saved_errno;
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
    const int saved_errno = errno;
    box_buf_free(&storage);
    errno = saved_errno;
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
    const int saved_errno = errno;
    box_buf_free(&storage);
    errno = saved_errno;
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
    const int saved_errno = errno;
    box_buf_free(&storage);
    errno = saved_errno;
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
    const int saved_errno = errno;
    box_buf_free(&storage);
    errno = saved_errno;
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
    const int saved_errno = errno;
    box_buf_free(&storage);
    errno = saved_errno;
    return result;
}
