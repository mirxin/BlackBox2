#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

#include "io_hooks.h"
#include "io_state.h"
#include "redirect.h"
#include "syscall_util.h"

// 目录枚举：把 opendir/scandir 的路径也映射到虚拟目录，
// 这样 readdir 得到的目录项与后续 open/stat 的重定向视图保持一致。
namespace box::io {

DIR *hooked_opendir(const char *pathname) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_opendir.get()) {
        return original(final_path);
    }

    const int fd = sys_open(final_path, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (fd < 0) {
        return nullptr;
    }
    DIR *dir = fdopendir(fd);
    if (dir == nullptr) {
        close(fd);
    }
    return dir;
}

int hooked_scandir(const char *pathname, struct dirent ***name_list,
                   int (*filter)(const struct dirent *),
                   int (*compar)(const struct dirent **, const struct dirent **)) {
    std::string storage;
    const char *final_path = apply_redirect(pathname, storage);

    if (auto original = g_scandir.get()) {
        return original(final_path, name_list, filter, compar);
    }
    return unsupported();
}

int hooked_scandirat(int dirfd, const char *pathname, struct dirent ***name_list,
                     int (*filter)(const struct dirent *),
                     int (*compar)(const struct dirent **, const struct dirent **)) {
    const AtPath at = redirect_at_path(dirfd, pathname);

    if (auto original = g_scandirat.get()) {
        return original(at.dirfd, at.path(), name_list, filter, compar);
    }
    return unsupported();
}

}  // namespace box::io
