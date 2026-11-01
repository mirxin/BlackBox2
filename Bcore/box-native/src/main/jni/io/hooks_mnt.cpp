#include <sys/mount.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 挂载、chroot、记账、交换、配额。
//
// 这些接口的路径直接进内核，中间没有 open/stat 可供拦截，也不会被别的 hook
// 间接覆盖，因此必须自己映射。它们都不在热点路径上，直接走 std::string 存储。
namespace box::io {

int hooked_mount(const char *source, const char *target, const char *filesystem_type,
                 unsigned long flags, const void *data) {
    // source 允许是 "none"/"tmpfs" 之类的伪设备名，不是路径，不能映射。
    std::string source_storage;
    const char *final_source =
            source != nullptr && source[0] == '/' ? apply_redirect(source, source_storage)
                                                  : source;
    std::string target_storage;
    const char *final_target = apply_redirect(target, target_storage);

    if (auto original = g_mount.get()) {
        return original(final_source, final_target, filesystem_type, flags, data);
    }
    return sys_mount(final_source, final_target, filesystem_type, flags, data);
}

int hooked_umount(const char *target) {
    std::string storage;
    const char *final_target = apply_redirect(target, storage);

    if (auto original = g_umount.get()) {
        return original(final_target);
    }
    return sys_umount2(final_target, 0);
}

int hooked_umount2(const char *target, int flags) {
    std::string storage;
    const char *final_target = apply_redirect(target, storage);

    if (auto original = g_umount2.get()) {
        return original(final_target, flags);
    }
    return sys_umount2(final_target, flags);
}

int hooked_chroot(const char *path) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    if (auto original = g_chroot.get()) {
        return original(final_path);
    }
    return sys_chroot(final_path);
}

int hooked_acct(const char *pathname) {
    // acct(nullptr) 是关闭记账，不是路径。
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_acct.get()) {
        return original(final_path);
    }
    return sys_acct(final_path);
}

int hooked_swapon(const char *path, int flags) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    if (auto original = g_swapon.get()) {
        return original(final_path, flags);
    }
    return sys_swapon(final_path, flags);
}

int hooked_swapoff(const char *path) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    if (auto original = g_swapoff.get()) {
        return original(final_path);
    }
    return sys_swapoff(final_path);
}

int hooked_quotactl(int cmd, const char *special, int id, char *addr) {
    // special 可以是设备路径，也可以是 "none"；只有绝对路径才需要映射。
    std::string storage;
    const char *final_special = special;
    if (special != nullptr && special[0] == '/') {
        final_special = apply_redirect(special, storage);
    }

    if (auto original = g_quotactl.get()) {
        return original(cmd, final_special, id, addr);
    }
    return sys_quotactl(cmd, final_special, id, addr);
}

}  // namespace box::io
