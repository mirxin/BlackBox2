#include <string>

#include "common/syscall_util.h"
#include "io/io.h"

// 路径直接进内核，没有 open/stat 可拦截，必须自己映射；不在热点路径，用 std::string。
namespace box {
namespace {

// 伪设备名（none/tmpfs）不是路径：只映射绝对路径。
const char *redirect_absolute_only(const char *path, std::string &storage) {
    if (path == nullptr || path[0] != '/') {
        return path;
    }
    return Io::apply_redirect(path, storage);
}

}  // namespace

int Io::hooked_mount(const char *source, const char *target, const char *filesystem_type,
                     unsigned long flags, const void *data) {
    std::string source_storage;
    const char *final_source = redirect_absolute_only(source, source_storage);
    std::string target_storage;
    const char *final_target = apply_redirect(target, target_storage);

    MountFunc original = reinterpret_cast<MountFunc>(Hook::slot_get(g_mount));
    if (original != nullptr) {
        return original(final_source, final_target, filesystem_type, flags, data);
    }
    return sys_mount(final_source, final_target, filesystem_type, flags, data);
}

int Io::hooked_umount(const char *target) {
    std::string storage;
    const char *final_target = apply_redirect(target, storage);

    UmountFunc original = reinterpret_cast<UmountFunc>(Hook::slot_get(g_umount));
    if (original != nullptr) {
        return original(final_target);
    }
    return sys_umount2(final_target, 0);
}

int Io::hooked_umount2(const char *target, int flags) {
    std::string storage;
    const char *final_target = apply_redirect(target, storage);

    Umount2Func original = reinterpret_cast<Umount2Func>(Hook::slot_get(g_umount2));
    if (original != nullptr) {
        return original(final_target, flags);
    }
    return sys_umount2(final_target, flags);
}

int Io::hooked_chroot(const char *path) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    ChrootFunc original = reinterpret_cast<ChrootFunc>(Hook::slot_get(g_chroot));
    if (original != nullptr) {
        return original(final_path);
    }
    return sys_chroot(final_path);
}

int Io::hooked_acct(const char *pathname) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    AcctFunc original = reinterpret_cast<AcctFunc>(Hook::slot_get(g_acct));
    if (original != nullptr) {
        return original(final_path);
    }
    return sys_acct(final_path);
}

int Io::hooked_swapon(const char *path, int flags) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    SwaponFunc original = reinterpret_cast<SwaponFunc>(Hook::slot_get(g_swapon));
    if (original != nullptr) {
        return original(final_path, flags);
    }
    return sys_swapon(final_path, flags);
}

int Io::hooked_swapoff(const char *path) {
    std::string storage;
    const char *final_path = apply_redirect(path, storage);

    SwapoffFunc original = reinterpret_cast<SwapoffFunc>(Hook::slot_get(g_swapoff));
    if (original != nullptr) {
        return original(final_path);
    }
    return sys_swapoff(final_path);
}

int Io::hooked_quotactl(int cmd, const char *special, int id, char *addr) {
    std::string storage;
    const char *final_special = redirect_absolute_only(special, storage);

    QuotactlFunc original = reinterpret_cast<QuotactlFunc>(Hook::slot_get(g_quotactl));
    if (original != nullptr) {
        return original(cmd, final_special, id, addr);
    }
    return sys_quotactl(cmd, final_special, id, addr);
}

}  // namespace box
