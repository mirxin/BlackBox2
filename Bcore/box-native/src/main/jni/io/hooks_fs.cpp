#include "common/syscall_util.h"
#include "io/io.h"

namespace box {

int Io::hooked_unlink(const char *pathname) {
    const char *path = apply_redirect_buf(pathname);

    UnlinkFunc original = reinterpret_cast<UnlinkFunc>(Hook::slot_get(g_unlink));
    if (original != nullptr) {
        return original(path);
    }
    return sys_unlink(path);
}

int Io::hooked_unlinkat(int dirfd, const char *pathname, int flags) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    UnlinkatFunc original = reinterpret_cast<UnlinkatFunc>(Hook::slot_get(g_unlinkat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), flags);
    }
    return sys_unlinkat(at.dirfd, at.path(), flags);
}

int Io::hooked_remove(const char *pathname) {
    const char *path = apply_redirect_buf(pathname);

    RemoveFunc original = reinterpret_cast<RemoveFunc>(Hook::slot_get(g_remove));
    if (original != nullptr) {
        return original(path);
    }
    return sys_remove(path);
}

int Io::hooked_rename(const char *oldpath, const char *newpath) {
    const char *old_final = apply_redirect_buf(oldpath);
    const char *new_final = apply_redirect_buf(newpath);

    RenameFunc original = reinterpret_cast<RenameFunc>(Hook::slot_get(g_rename));
    if (original != nullptr) {
        return original(old_final, new_final);
    }
    return sys_rename(old_final, new_final);
}

int Io::hooked_renameat(int olddirfd, const char *oldpath, int newdirfd,
                        const char *newpath) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);

    RenameatFunc original = reinterpret_cast<RenameatFunc>(Hook::slot_get(g_renameat));
    if (original != nullptr) {
        return original(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path());
    }
    return sys_renameat(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path());
}

int Io::hooked_renameat2(int olddirfd, const char *oldpath, int newdirfd,
                         const char *newpath, unsigned int flags) {
    const AtPathView old_at = redirect_at_path_buf(olddirfd, oldpath);
    const AtPathView new_at = redirect_at_path_buf(newdirfd, newpath);

    Renameat2Func original = reinterpret_cast<Renameat2Func>(Hook::slot_get(g_renameat2));
    if (original != nullptr) {
        return original(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(), flags);
    }
    return sys_renameat2(old_at.dirfd, old_at.path(), new_at.dirfd, new_at.path(), flags);
}

int Io::hooked_mkdir(const char *pathname, mode_t mode) {
    const char *path = apply_redirect_buf(pathname);

    MkdirFunc original = reinterpret_cast<MkdirFunc>(Hook::slot_get(g_mkdir));
    if (original != nullptr) {
        return original(path, mode);
    }
    return sys_mkdir(path, mode);
}

int Io::hooked_mkdirat(int dirfd, const char *pathname, mode_t mode) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    MkdiratFunc original = reinterpret_cast<MkdiratFunc>(Hook::slot_get(g_mkdirat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), mode);
    }
    return sys_mkdirat(at.dirfd, at.path(), mode);
}

int Io::hooked_rmdir(const char *pathname) {
    const char *path = apply_redirect_buf(pathname);

    RmdirFunc original = reinterpret_cast<RmdirFunc>(Hook::slot_get(g_rmdir));
    if (original != nullptr) {
        return original(path);
    }
    return sys_rmdir(path);
}

int Io::hooked_mknod(const char *pathname, mode_t mode, dev_t dev) {
    const char *path = apply_redirect_buf(pathname);

    MknodFunc original = reinterpret_cast<MknodFunc>(Hook::slot_get(g_mknod));
    if (original != nullptr) {
        return original(path, mode, dev);
    }
    return sys_mknod(path, mode, dev);
}

int Io::hooked_mknodat(int dirfd, const char *pathname, mode_t mode, dev_t dev) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    MknodatFunc original = reinterpret_cast<MknodatFunc>(Hook::slot_get(g_mknodat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), mode, dev);
    }
    return sys_mknodat(at.dirfd, at.path(), mode, dev);
}

int Io::hooked_mkfifo(const char *pathname, mode_t mode) {
    const char *path = apply_redirect_buf(pathname);

    MkfifoFunc original = reinterpret_cast<MkfifoFunc>(Hook::slot_get(g_mkfifo));
    if (original != nullptr) {
        return original(path, mode);
    }
    return sys_mkfifo(path, mode);
}

int Io::hooked_mkfifoat(int dirfd, const char *pathname, mode_t mode) {
    const AtPathView at = redirect_at_path_buf(dirfd, pathname);

    MkfifoatFunc original = reinterpret_cast<MkfifoatFunc>(Hook::slot_get(g_mkfifoat));
    if (original != nullptr) {
        return original(at.dirfd, at.path(), mode);
    }
    return sys_mkfifoat(at.dirfd, at.path(), mode);
}

}  // namespace box
