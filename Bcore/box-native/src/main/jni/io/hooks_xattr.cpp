#include <stdint.h>

#include "common/syscall_util.h"
#include "io/io.h"

namespace box {

ssize_t Io::hooked_getxattr(const char *pathname, const char *name, void *value,
                            size_t size) {
    const char *path = apply_redirect_buf(pathname);

    GetxattrFunc original = reinterpret_cast<GetxattrFunc>(Hook::slot_get(g_getxattr));
    if (original != nullptr) {
        return original(path, name, value, size);
    }
    return sys_getxattr(path, name, value, size);
}

ssize_t Io::hooked_lgetxattr(const char *pathname, const char *name, void *value,
                             size_t size) {
    const char *path = apply_redirect_buf(pathname);

    GetxattrFunc original = reinterpret_cast<GetxattrFunc>(Hook::slot_get(g_lgetxattr));
    if (original != nullptr) {
        return original(path, name, value, size);
    }
    return sys_lgetxattr(path, name, value, size);
}

ssize_t Io::hooked_setxattr(const char *pathname, const char *name, const void *value,
                            size_t size, int flags) {
    const char *path = apply_redirect_buf(pathname);

    SetxattrFunc original = reinterpret_cast<SetxattrFunc>(Hook::slot_get(g_setxattr));
    if (original != nullptr) {
        return original(path, name, value, size, flags);
    }
    return sys_setxattr(path, name, value, size, flags);
}

ssize_t Io::hooked_lsetxattr(const char *pathname, const char *name, const void *value,
                             size_t size, int flags) {
    const char *path = apply_redirect_buf(pathname);

    SetxattrFunc original = reinterpret_cast<SetxattrFunc>(Hook::slot_get(g_lsetxattr));
    if (original != nullptr) {
        return original(path, name, value, size, flags);
    }
    return sys_lsetxattr(path, name, value, size, flags);
}

ssize_t Io::hooked_listxattr(const char *pathname, char *list, size_t size) {
    const char *path = apply_redirect_buf(pathname);

    ListxattrFunc original = reinterpret_cast<ListxattrFunc>(Hook::slot_get(g_listxattr));
    if (original != nullptr) {
        return original(path, list, size);
    }
    return sys_listxattr(path, list, size);
}

ssize_t Io::hooked_llistxattr(const char *pathname, char *list, size_t size) {
    const char *path = apply_redirect_buf(pathname);

    ListxattrFunc original = reinterpret_cast<ListxattrFunc>(Hook::slot_get(g_llistxattr));
    if (original != nullptr) {
        return original(path, list, size);
    }
    return sys_llistxattr(path, list, size);
}

int Io::hooked_removexattr(const char *pathname, const char *name) {
    const char *path = apply_redirect_buf(pathname);

    RemovexattrFunc original = reinterpret_cast<RemovexattrFunc>(Hook::slot_get(g_removexattr));
    if (original != nullptr) {
        return original(path, name);
    }
    return sys_removexattr(path, name);
}

int Io::hooked_lremovexattr(const char *pathname, const char *name) {
    const char *path = apply_redirect_buf(pathname);

    RemovexattrFunc original = reinterpret_cast<RemovexattrFunc>(Hook::slot_get(g_lremovexattr));
    if (original != nullptr) {
        return original(path, name);
    }
    return sys_lremovexattr(path, name);
}

int Io::hooked_inotify_add_watch(int fd, const char *pathname, uint32_t mask) {
    const char *path = apply_redirect_buf(pathname);

    InotifyAddWatchFunc original =
            reinterpret_cast<InotifyAddWatchFunc>(Hook::slot_get(g_inotify_add_watch));
    if (original != nullptr) {
        return original(fd, path, mask);
    }
    return sys_inotify_add_watch(fd, path, mask);
}

}  // namespace box
