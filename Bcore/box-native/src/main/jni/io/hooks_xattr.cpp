#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 扩展属性与 inotify：路径都是输入侧，直接映射即可。
namespace box::io {

ssize_t hooked_getxattr(const char *pathname, const char *name, void *value,
                        size_t size) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_getxattr.get()) {
        return original(final_path, name, value, size);
    }
    return unsupported_size();
}

ssize_t hooked_lgetxattr(const char *pathname, const char *name, void *value,
                         size_t size) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lgetxattr.get()) {
        return original(final_path, name, value, size);
    }
    return unsupported_size();
}

ssize_t hooked_setxattr(const char *pathname, const char *name, const void *value,
                        size_t size, int flags) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_setxattr.get()) {
        return original(final_path, name, value, size, flags);
    }
    return unsupported_size();
}

ssize_t hooked_lsetxattr(const char *pathname, const char *name, const void *value,
                         size_t size, int flags) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lsetxattr.get()) {
        return original(final_path, name, value, size, flags);
    }
    return unsupported_size();
}

ssize_t hooked_listxattr(const char *pathname, char *list, size_t size) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_listxattr.get()) {
        return original(final_path, list, size);
    }
    return unsupported_size();
}

ssize_t hooked_llistxattr(const char *pathname, char *list, size_t size) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_llistxattr.get()) {
        return original(final_path, list, size);
    }
    return unsupported_size();
}

int hooked_removexattr(const char *pathname, const char *name) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_removexattr.get()) {
        return original(final_path, name);
    }
    return unsupported();
}

int hooked_lremovexattr(const char *pathname, const char *name) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_lremovexattr.get()) {
        return original(final_path, name);
    }
    return unsupported();
}

int hooked_inotify_add_watch(int fd, const char *pathname, uint32_t mask) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_inotify_add_watch.get()) {
        return original(fd, final_path, mask);
    }
    return unsupported();
}

}  // namespace box::io
