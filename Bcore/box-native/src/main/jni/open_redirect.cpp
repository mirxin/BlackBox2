#include "open_redirect.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <limits.h>
#include <atomic>
#include <string>
#include <vector>

#include "log.h"
#include "vmcore.hpp"
#include "dobby.h"

// ==================== 函数指针类型 ====================
typedef int (*open_func_t)(const char *, int, ...);
typedef int (*openat_func_t)(int, const char *, int, ...);
typedef int (*open64_func_t)(const char *, int, ...);
typedef FILE *(*fopen_func_t)(const char *, const char *);
typedef int (*access_func_t)(const char *, int);
typedef int (*stat_func_t)(const char *, struct stat *);
typedef int (*stat64_func_t)(const char *, struct stat64 *);
typedef int (*lstat_func_t)(const char *, struct stat *);
typedef int (*unlink_func_t)(const char *);
typedef int (*unlinkat_func_t)(int, const char *, int);
typedef int (*rename_func_t)(const char *, const char *);
typedef int (*renameat_func_t)(int, const char *, int, const char *);
typedef int (*mkdir_func_t)(const char *, mode_t);
typedef int (*mkdirat_func_t)(int, const char *, mode_t);
typedef int (*rmdir_func_t)(const char *);
typedef int (*chmod_func_t)(const char *, mode_t);
typedef int (*fchmod_func_t)(int, mode_t);
typedef int (*fchmodat_func_t)(int, const char *, mode_t, int);

// ==================== 原始函数指针 ====================
static open_func_t original_open = nullptr;
static openat_func_t original_openat = nullptr;
static open64_func_t original_open64 = nullptr;
static fopen_func_t original_fopen = nullptr;
static access_func_t original_access = nullptr;
static stat_func_t original_stat = nullptr;
static stat64_func_t original_stat64 = nullptr;
static lstat_func_t original_lstat = nullptr;
static unlink_func_t original_unlink = nullptr;
static unlinkat_func_t original_unlinkat = nullptr;
static rename_func_t original_rename = nullptr;
static renameat_func_t original_renameat = nullptr;
static mkdir_func_t original_mkdir = nullptr;
static mkdirat_func_t original_mkdirat = nullptr;
static rmdir_func_t original_rmdir = nullptr;
static chmod_func_t original_chmod = nullptr;
static fchmod_func_t original_fchmod = nullptr;
static fchmodat_func_t original_fchmodat = nullptr;

// 每个 hook 是否可用
static bool ok_open = false;
static bool ok_openat = false;
static bool ok_open64 = false;
static bool ok_fopen = false;
static bool ok_access = false;
static bool ok_stat = false;
static bool ok_stat64 = false;
static bool ok_lstat = false;
static bool ok_unlink = false;
static bool ok_unlinkat = false;
static bool ok_rename = false;
static bool ok_renameat = false;
static bool ok_mkdir = false;
static bool ok_mkdirat = false;
static bool ok_rmdir = false;
static bool ok_chmod = false;
static bool ok_fchmod = false;
static bool ok_fchmodat = false;

static std::atomic<bool> initialized{false};

// ==================== 路径处理 ====================

static std::string normalize_path(const std::string &raw)
{
    if (raw.empty())
        return raw;

    std::vector<std::string> parts;
    for (size_t i = 0; i < raw.size();)
    {
        while (i < raw.size() && raw[i] == '/')
            ++i;
        if (i >= raw.size())
            break;
        size_t start = i;
        while (i < raw.size() && raw[i] != '/')
            ++i;
        std::string part = raw.substr(start, i - start);
        if (part == ".")
            continue;
        if (part == "..")
        {
            if (!parts.empty())
                parts.pop_back();
            continue;
        }
        parts.push_back(part);
    }

    if (parts.empty())
    {
        return (raw[0] == '/') ? std::string("/") : std::string();
    }

    std::string normalized;
    if (raw[0] == '/')
        normalized.push_back('/');
    for (size_t i = 0; i < parts.size(); ++i)
    {
        if (i > 0 || raw[0] == '/')
            normalized += "/";
        normalized += parts[i];
    }
    return normalized;
}

// 把 dirfd + 相对路径拼成绝对路径；失败返回空
static std::string resolve_at_path(int dirfd, const char *pathname)
{
    if (!pathname)
        return std::string();
    if (pathname[0] == '/')
        return std::string(pathname);

    char proc[64];
    snprintf(proc, sizeof(proc), "/proc/self/fd/%d", dirfd);
    char link[PATH_MAX];
    ssize_t n = readlink(proc, link, sizeof(link) - 1);
    if (n <= 0)
        return std::string();
    link[n] = '\0';

    std::string full(link);
    if (!full.empty() && full.back() != '/')
        full += "/";
    full += pathname;
    return full;
}

// 返回重定向后的路径。若无需重定向，返回空字符串。
static std::string try_redirect(const char *path)
{
    if (!path)
        return std::string();

    const char *redirected = redirectPathString(path);
    if (!redirected)
        return std::string();

    std::string sanitized = normalize_path(redirected);
    free((void *)redirected);

    if (sanitized.empty())
        return std::string();
    if (sanitized == path)
        return std::string();
    return sanitized;
}

// ==================== syscall 回退 ====================

static int sys_openat_fallback(const char *path, int flags, mode_t mode)
{
    return (int)syscall(SYS_openat, AT_FDCWD, path, flags, mode);
}
static int sys_openat_dir_fallback(int dirfd, const char *path, int flags, mode_t mode)
{
    return (int)syscall(SYS_openat, dirfd, path, flags, mode);
}
static int sys_access_fallback(const char *path, int mode)
{
    return (int)syscall(SYS_faccessat, AT_FDCWD, path, mode, 0);
}
static int sys_unlink_fallback(const char *path)
{
    return (int)syscall(SYS_unlinkat, AT_FDCWD, path, 0);
}
static int sys_unlinkat_fallback(int dirfd, const char *path, int flags)
{
    return (int)syscall(SYS_unlinkat, dirfd, path, flags);
}
static int sys_rename_fallback(const char *a, const char *b)
{
    return (int)syscall(SYS_renameat, AT_FDCWD, a, AT_FDCWD, b);
}
static int sys_renameat_fallback(int da, const char *a, int db, const char *b)
{
    return (int)syscall(SYS_renameat, da, a, db, b);
}
static int sys_mkdir_fallback(const char *path, mode_t mode)
{
    return (int)syscall(SYS_mkdirat, AT_FDCWD, path, mode);
}
static int sys_mkdirat_fallback(int dirfd, const char *path, mode_t mode)
{
    return (int)syscall(SYS_mkdirat, dirfd, path, mode);
}

static int sys_chmod_fallback(const char *path, mode_t mode)
{
    return (int)syscall(SYS_fchmodat, AT_FDCWD, path, mode, 0);
}

static int sys_fchmodat_fallback(int dirfd, const char *path, mode_t mode, int flags)
{
    return (int)syscall(SYS_fchmodat, dirfd, path, mode, flags);
}

static int sys_fchmod_fallback(int fd, mode_t mode)
{
    return (int)syscall(SYS_fchmod, fd, mode);
}
// ==================== Hook 实现 ====================

static int hooked_open(const char *pathname, int flags, ...)
{
    mode_t mode = 0;
    if (flags & (O_CREAT | O_TMPFILE))
    {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    if (!initialized.load(std::memory_order_acquire))
    {
        // 初始化未完成，直接 syscall，绝不碰 original
        return sys_openat_fallback(pathname, flags, mode);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_open && original_open)
    {
        return original_open(final_path, flags, mode);
    }
    return sys_openat_fallback(final_path, flags, mode);
}

static int hooked_openat(int dirfd, const char *pathname, int flags, ...)
{
    mode_t mode = 0;
    if (flags & (O_CREAT | O_TMPFILE))
    {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_openat_dir_fallback(dirfd, pathname, flags, mode);
    }

    // 先拼绝对路径再重定向
    std::string full = resolve_at_path(dirfd, pathname);
    std::string redir;
    if (!full.empty())
        redir = try_redirect(full.c_str());

    if (!redir.empty())
    {
        if (ok_openat && original_openat)
        {
            return original_openat(AT_FDCWD, redir.c_str(), flags, mode);
        }
        return sys_openat_dir_fallback(AT_FDCWD, redir.c_str(), flags, mode);
    }

    if (ok_openat && original_openat)
    {
        return original_openat(dirfd, pathname, flags, mode);
    }
    return sys_openat_dir_fallback(dirfd, pathname, flags, mode);
}

static int hooked_open64(const char *pathname, int flags, ...)
{
    mode_t mode = 0;
    if (flags & (O_CREAT | O_TMPFILE))
    {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_openat_fallback(pathname, flags, mode);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_open64 && original_open64)
    {
        return original_open64(final_path, flags, mode);
    }
    // open64 失败时退回 openat，再退回 syscall
    if (ok_open && original_open)
    {
        return original_open(final_path, flags, mode);
    }
    return sys_openat_fallback(final_path, flags, mode);
}

static FILE *hooked_fopen(const char *pathname, const char *mode)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        if (ok_fopen && original_fopen)
            return original_fopen(pathname, mode);
        // 没有 original，走 open + fdopen
        int fd = sys_openat_fallback(pathname, O_RDONLY, 0);
        if (fd < 0)
            return nullptr;
        FILE *f = fdopen(fd, mode);
        if (!f)
            close(fd);
        return f;
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_fopen && original_fopen)
        return original_fopen(final_path, mode);

    int fd = sys_openat_fallback(final_path, O_RDONLY, 0);
    if (fd < 0)
        return nullptr;
    FILE *f = fdopen(fd, mode);
    if (!f)
        close(fd);
    return f;
}

static int hooked_access(const char *pathname, int mode)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_access_fallback(pathname, mode);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_access && original_access)
        return original_access(final_path, mode);
    return sys_access_fallback(final_path, mode);
}

static int hooked_stat(const char *pathname, struct stat *buf)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        // 退回 syscall fstatat
        return (int)syscall(SYS_newfstatat, AT_FDCWD, pathname, buf, 0);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_stat && original_stat)
        return original_stat(final_path, buf);
    return (int)syscall(SYS_newfstatat, AT_FDCWD, final_path, buf, 0);
}

static int hooked_stat64(const char *pathname, struct stat64 *buf)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return (int)syscall(SYS_newfstatat, AT_FDCWD, pathname, buf, 0);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_stat64 && original_stat64)
        return original_stat64(final_path, buf);
    if (ok_stat && original_stat)
    {
        return original_stat(final_path, (struct stat *)buf);
    }
    return (int)syscall(SYS_newfstatat, AT_FDCWD, final_path, buf, 0);
}

static int hooked_lstat(const char *pathname, struct stat *buf)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return (int)syscall(SYS_newfstatat, AT_FDCWD, pathname, buf, AT_SYMLINK_NOFOLLOW);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_lstat && original_lstat)
        return original_lstat(final_path, buf);
    return (int)syscall(SYS_newfstatat, AT_FDCWD, final_path, buf, AT_SYMLINK_NOFOLLOW);
}

static int hooked_unlink(const char *pathname)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_unlink_fallback(pathname);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_unlink && original_unlink)
        return original_unlink(final_path);
    return sys_unlink_fallback(final_path);
}

static int hooked_unlinkat(int dirfd, const char *pathname, int flags)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_unlinkat_fallback(dirfd, pathname, flags);
    }

    std::string full = resolve_at_path(dirfd, pathname);
    std::string redir;
    if (!full.empty())
        redir = try_redirect(full.c_str());

    if (!redir.empty())
    {
        if (ok_unlinkat && original_unlinkat)
        {
            return original_unlinkat(AT_FDCWD, redir.c_str(), flags);
        }
        return sys_unlinkat_fallback(AT_FDCWD, redir.c_str(), flags);
    }

    if (ok_unlinkat && original_unlinkat)
    {
        return original_unlinkat(dirfd, pathname, flags);
    }
    return sys_unlinkat_fallback(dirfd, pathname, flags);
}

static int hooked_rename(const char *oldpath, const char *newpath)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_rename_fallback(oldpath, newpath);
    }

    std::string old_redir = try_redirect(oldpath);
    std::string new_redir = try_redirect(newpath);
    const char *old_final = old_redir.empty() ? oldpath : old_redir.c_str();
    const char *new_final = new_redir.empty() ? newpath : new_redir.c_str();

    if (ok_rename && original_rename)
        return original_rename(old_final, new_final);
    return sys_rename_fallback(old_final, new_final);
}

static int hooked_renameat(int olddirfd, const char *oldpath,
                           int newdirfd, const char *newpath)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_renameat_fallback(olddirfd, oldpath, newdirfd, newpath);
    }

    // 1. 把两边都解析成绝对路径（如果本来就是绝对路径，原样返回）
    std::string old_full = resolve_at_path(olddirfd, oldpath);
    std::string new_full = resolve_at_path(newdirfd, newpath);

    // 2. 解析失败时，退回原始调用，交给 syscall
    if (old_full.empty() || new_full.empty())
    {
        return sys_renameat_fallback(olddirfd, oldpath, newdirfd, newpath);
    }

    // 3. 尝试重定向；不需要重定向时，try_redirect 返回空
    std::string old_redir = try_redirect(old_full.c_str());
    std::string new_redir = try_redirect(new_full.c_str());

    // 4. 只要解析出了绝对路径，就统一用 AT_FDCWD + 绝对路径
    //    重定向后的路径优先，否则用原绝对路径
    const char *o = old_redir.empty() ? old_full.c_str() : old_redir.c_str();
    const char *n = new_redir.empty() ? new_full.c_str() : new_redir.c_str();

    // 5. 优先走 original（如果 hook 安装成功），否则走 syscall
    if (ok_renameat && original_renameat)
    {
        return original_renameat(AT_FDCWD, o, AT_FDCWD, n);
    }
    return sys_renameat_fallback(AT_FDCWD, o, AT_FDCWD, n);
}

static int hooked_mkdir(const char *pathname, mode_t mode)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_mkdir_fallback(pathname, mode);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_mkdir && original_mkdir)
        return original_mkdir(final_path, mode);
    return sys_mkdir_fallback(final_path, mode);
}

static int hooked_mkdirat(int dirfd, const char *pathname, mode_t mode)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_mkdirat_fallback(dirfd, pathname, mode);
    }

    std::string full = resolve_at_path(dirfd, pathname);
    std::string redir;
    if (!full.empty())
        redir = try_redirect(full.c_str());

    if (!redir.empty())
    {
        if (ok_mkdirat && original_mkdirat)
        {
            return original_mkdirat(AT_FDCWD, redir.c_str(), mode);
        }
        return sys_mkdirat_fallback(AT_FDCWD, redir.c_str(), mode);
    }

    if (ok_mkdirat && original_mkdirat)
    {
        return original_mkdirat(dirfd, pathname, mode);
    }
    return sys_mkdirat_fallback(dirfd, pathname, mode);
}

static int hooked_rmdir(const char *pathname)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return (int)syscall(SYS_unlinkat, AT_FDCWD, pathname, AT_REMOVEDIR);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_rmdir && original_rmdir)
        return original_rmdir(final_path);
    return (int)syscall(SYS_unlinkat, AT_FDCWD, final_path, AT_REMOVEDIR);
}
static int hooked_chmod(const char *pathname, mode_t mode)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_chmod_fallback(pathname, mode);
    }

    std::string redir = try_redirect(pathname);
    const char *final_path = redir.empty() ? pathname : redir.c_str();

    if (ok_chmod && original_chmod)
    {
        return original_chmod(final_path, mode);
    }
    return sys_chmod_fallback(final_path, mode);
}

static int hooked_fchmod(int fd, mode_t mode)
{
    // fchmod 只拿到 fd，拿不到路径，无法做路径重定向。
    // 这里只做转发，保证不破坏原有行为。
    if (ok_fchmod && original_fchmod)
    {
        return original_fchmod(fd, mode);
    }
    return sys_fchmod_fallback(fd, mode);
}

static int hooked_fchmodat(int dirfd, const char *pathname, mode_t mode, int flags)
{
    if (!initialized.load(std::memory_order_acquire))
    {
        return sys_fchmodat_fallback(dirfd, pathname, mode, flags);
    }

    // 先拼绝对路径再重定向
    std::string full = resolve_at_path(dirfd, pathname);
    std::string redir;
    if (!full.empty())
    {
        redir = try_redirect(full.c_str());
    }

    if (!redir.empty())
    {
        if (ok_fchmodat && original_fchmodat)
        {
            return original_fchmodat(AT_FDCWD, redir.c_str(), mode, flags);
        }
        return sys_fchmodat_fallback(AT_FDCWD, redir.c_str(), mode, flags);
    }

    if (ok_fchmodat && original_fchmodat)
    {
        return original_fchmodat(dirfd, pathname, mode, flags);
    }
    return sys_fchmodat_fallback(dirfd, pathname, mode, flags);
}
// ==================== Hook 安装辅助 ====================

static void *libc_sym(void *handle, const char *name)
{
    void *p = dlsym(handle, name);
    if (!p)
        LOGW("dlsym libc %s failed: %s", name, dlerror());
    return p;
}

// 安装一个 hook，返回是否成功
static bool install_hook(void *target, dobby_dummy_func_t replacement,
                         dobby_dummy_func_t *backup, const char *name)
{
    if (!target)
    {
        LOGE("hook %s: target null", name);
        return false;
    }
    int ret = DobbyHook(target, replacement, backup);
    if (ret != 0)
    {
        LOGE("hook %s failed: %d", name, ret);
        *backup = nullptr;
        return false;
    }
    LOGI("hook %s ok", name);
    return true;
}

// ==================== 初始化 ====================

void init_file_redirect_hooks()
{
    bool expected = false;
    if (!initialized.compare_exchange_strong(expected, false))
    {
        LOGI("File redirect hooks already initialized");
        return;
    }

    LOGI("Initializing file redirect hooks...");

    // 用 libc.so 句柄，避免 RTLD_DEFAULT 拿到被代理过的符号
    void *libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    if (!libc)
    {
        LOGE("dlopen libc.so failed: %s", dlerror());
        return;
    }

    void *open_addr = libc_sym(libc, "open");
    void *openat_addr = libc_sym(libc, "openat");
    void *open64_addr = libc_sym(libc, "open64");
    void *fopen_addr = libc_sym(libc, "fopen");
    void *access_addr = libc_sym(libc, "access");
    void *stat_addr = libc_sym(libc, "stat");
    void *stat64_addr = libc_sym(libc, "stat64");
    void *lstat_addr = libc_sym(libc, "lstat");
    void *unlink_addr = libc_sym(libc, "unlink");
    void *unlinkat_addr = libc_sym(libc, "unlinkat");
    void *rename_addr = libc_sym(libc, "rename");
    void *renameat_addr = libc_sym(libc, "renameat");
    void *mkdir_addr = libc_sym(libc, "mkdir");
    void *mkdirat_addr = libc_sym(libc, "mkdirat");
    void *rmdir_addr = libc_sym(libc, "rmdir");
    void *chmod_addr = libc_sym(libc, "chmod");
    void *fchmod_addr = libc_sym(libc, "fchmod");
    void *fchmodat_addr = libc_sym(libc, "fchmodat");

    // ... 在安装 openat 之后 ...
    // ok_open64 = install_hook(open64_addr, (dobby_dummy_func_t)hooked_open64, (dobby_dummy_func_t *)&original_open64, "open64");
    // ok_stat64 = install_hook(stat64_addr, (dobby_dummy_func_t)hooked_stat64, (dobby_dummy_func_t *)&original_stat64, "stat64");

    ok_open = install_hook(open_addr, (dobby_dummy_func_t)hooked_open, (dobby_dummy_func_t *)&original_open, "open");
    ok_openat = install_hook(openat_addr, (dobby_dummy_func_t)hooked_openat, (dobby_dummy_func_t *)&original_openat, "openat");
    ok_fopen = install_hook(fopen_addr, (dobby_dummy_func_t)hooked_fopen, (dobby_dummy_func_t *)&original_fopen, "fopen");
    ok_access = install_hook(access_addr, (dobby_dummy_func_t)hooked_access, (dobby_dummy_func_t *)&original_access, "access");
    ok_stat = install_hook(stat_addr, (dobby_dummy_func_t)hooked_stat, (dobby_dummy_func_t *)&original_stat, "stat");
    ok_lstat = install_hook(lstat_addr, (dobby_dummy_func_t)hooked_lstat, (dobby_dummy_func_t *)&original_lstat, "lstat");
    ok_unlink = install_hook(unlink_addr, (dobby_dummy_func_t)hooked_unlink, (dobby_dummy_func_t *)&original_unlink, "unlink");
    ok_unlinkat = install_hook(unlinkat_addr, (dobby_dummy_func_t)hooked_unlinkat, (dobby_dummy_func_t *)&original_unlinkat, "unlinkat");
    ok_rename = install_hook(rename_addr, (dobby_dummy_func_t)hooked_rename, (dobby_dummy_func_t *)&original_rename, "rename");
    ok_renameat = install_hook(renameat_addr, (dobby_dummy_func_t)hooked_renameat, (dobby_dummy_func_t *)&original_renameat, "renameat");
    ok_mkdir = install_hook(mkdir_addr, (dobby_dummy_func_t)hooked_mkdir, (dobby_dummy_func_t *)&original_mkdir, "mkdir");
    ok_mkdirat = install_hook(mkdirat_addr, (dobby_dummy_func_t)hooked_mkdirat, (dobby_dummy_func_t *)&original_mkdirat, "mkdirat");
    ok_rmdir = install_hook(rmdir_addr, (dobby_dummy_func_t)hooked_rmdir, (dobby_dummy_func_t *)&original_rmdir, "rmdir");
    ok_chmod = install_hook(chmod_addr, (dobby_dummy_func_t)hooked_chmod, (dobby_dummy_func_t *)&original_chmod, "chmod");
    ok_fchmod = install_hook(fchmod_addr, (dobby_dummy_func_t)hooked_fchmod, (dobby_dummy_func_t *)&original_fchmod, "fchmod");
    ok_fchmodat = install_hook(fchmodat_addr, (dobby_dummy_func_t)hooked_fchmodat, (dobby_dummy_func_t *)&original_fchmodat, "fchmodat");

    // 所有 hook 安装完成后再置位，回调里 acquire 读
    initialized.store(true, std::memory_order_release);
    LOGI("File redirect hooks initialization complete");
}