#include <sys/mount.h>

#include <string>

#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 挂载、chroot、记账、交换、配额。
// 这些路径直接进内核，中间没有 open/stat 可拦截，必须自己映射；都不在热点路径上，
// 因此用 std::string 存储映射结果。
namespace box::io {
namespace {

// 伪设备名（"none"/"tmpfs"）不是路径，只有绝对路径才映射。
const char *redirect_absolute_only(const char *path, std::string &storage) {
    if (path == nullptr || path[0] != '/') {
        return path;
    }
    return apply_redirect(path, storage);
}

}  // namespace

int hooked_mount(const char *source, const char *target, const char *filesystem_type,
                 unsigned long flags, const void *data) {
    std::string source_storage;
    const char *final_source = redirect_absolute_only(source, source_storage);
    std::string target_storage;
    const char *final_target = apply_redirect(target, target_storage);

    return dispatch(pick_original(g_mount), sys_mount, final_source, final_target,
                    filesystem_type, flags, data);
}

int hooked_umount(const char *target) {
    std::string storage;
    const char *final_target = apply_redirect(target, storage);
    if (auto original = pick_original(g_umount)) {
        return original(final_target);
    }
    return sys_umount2(final_target, 0);
}

int hooked_umount2(const char *target, int flags) {
    std::string storage;
    const char *final_target = apply_redirect(target, storage);
    return dispatch(pick_original(g_umount2), sys_umount2, final_target, flags);
}

int hooked_chroot(const char *path) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);
    return dispatch(pick_original(g_chroot), sys_chroot, final_path);
}

// acct(nullptr) 是关闭记账，不是路径。
int hooked_acct(const char *pathname) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);
    return dispatch(pick_original(g_acct), sys_acct, final_path);
}

int hooked_swapon(const char *path, int flags) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);
    return dispatch(pick_original(g_swapon), sys_swapon, final_path, flags);
}

int hooked_swapoff(const char *path) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);
    return dispatch(pick_original(g_swapoff), sys_swapoff, final_path);
}

// special 可以是设备路径，也可以是 "none"。
int hooked_quotactl(int cmd, const char *special, int id, char *addr) {
    std::string storage;
    const char *final_special = redirect_absolute_only(special, storage);
    return dispatch(pick_original(g_quotactl), sys_quotactl, cmd, final_special, id, addr);
}

}  // namespace box::io
