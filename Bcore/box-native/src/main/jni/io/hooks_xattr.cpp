#include "hook_call.h"
#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 扩展属性与 inotify：路径只作为输入，映射即可。
namespace box::io {

ssize_t hooked_getxattr(const char *pathname, const char *name, void *value,
                        size_t size) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_getxattr), sys_getxattr, final_path, name, value,
                    size);
}

ssize_t hooked_lgetxattr(const char *pathname, const char *name, void *value,
                         size_t size) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_lgetxattr), sys_lgetxattr, final_path, name, value,
                    size);
}

ssize_t hooked_setxattr(const char *pathname, const char *name, const void *value,
                        size_t size, int flags) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_setxattr), sys_setxattr, final_path, name, value,
                    size, flags);
}

ssize_t hooked_lsetxattr(const char *pathname, const char *name, const void *value,
                         size_t size, int flags) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_lsetxattr), sys_lsetxattr, final_path, name, value,
                    size, flags);
}

ssize_t hooked_listxattr(const char *pathname, char *list, size_t size) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_listxattr), sys_listxattr, final_path, list, size);
}

ssize_t hooked_llistxattr(const char *pathname, char *list, size_t size) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_llistxattr), sys_llistxattr, final_path, list, size);
}

int hooked_removexattr(const char *pathname, const char *name) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_removexattr), sys_removexattr, final_path, name);
}

int hooked_lremovexattr(const char *pathname, const char *name) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_lremovexattr), sys_lremovexattr, final_path, name);
}

int hooked_inotify_add_watch(int fd, const char *pathname, uint32_t mask) {
    const char *final_path = apply_redirect_buf(pathname);
    return dispatch(pick_original(g_inotify_add_watch), sys_inotify_add_watch, fd,
                    final_path, mask);
}

}  // namespace box::io
