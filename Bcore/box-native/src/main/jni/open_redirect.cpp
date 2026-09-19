#include "open_redirect.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cstring>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <vector>

#include "log.h"
#include "vmcore.hpp"
#include "dobby.h"

// 函数指针类型定义
typedef int (*open_func_t)(const char* pathname, int flags, ...);
typedef int (*openat_func_t)(int dirfd, const char* pathname, int flags, ...);
typedef int (*open64_func_t)(const char* pathname, int flags, ...);
typedef FILE* (*fopen_func_t)(const char* pathname, const char* mode);
typedef int (*access_func_t)(const char* pathname, int mode);
typedef int (*stat_func_t)(const char* pathname, struct stat* buf);
typedef int (*stat64_func_t)(const char* pathname, struct stat64* buf);
typedef int (*lstat_func_t)(const char* pathname, struct stat* buf);
typedef int (*unlink_func_t)(const char* pathname);
typedef int (*unlinkat_func_t)(int dirfd, const char* pathname, int flags);
typedef int (*rename_func_t)(const char* oldpath, const char* newpath);
typedef int (*renameat_func_t)(int olddirfd, const char* oldpath, int newdirfd, const char* newpath);
typedef int (*mkdir_func_t)(const char* pathname, mode_t mode);
typedef int (*mkdirat_func_t)(int dirfd, const char* pathname, mode_t mode);
typedef int (*rmdir_func_t)(const char* pathname);

// 原始函数指针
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

// 是否已初始化
static bool initialized = false;

// 辅助函数：安全地拷贝重定向后的路径
static char* safe_strdup(const char* str) {
    if (!str) return nullptr;
    size_t len = strlen(str) + 1;
    char* result = (char*)malloc(len);
    if (result) {
        memcpy(result, str, len);
    }
    return result;
}

static std::string normalize_redirect_path(const std::string& raw) {
    if (raw.empty()) {
        return std::string();
    }

    std::vector<std::string> parts;
    for (size_t i = 0; i < raw.size();) {
        while (i < raw.size() && raw[i] == '/') {
            ++i;
        }
        if (i >= raw.size()) {
            break;
        }
        size_t start = i;
        while (i < raw.size() && raw[i] != '/') {
            ++i;
        }
        std::string part = raw.substr(start, i - start);
        if (part == ".") {
            continue;
        }
        if (part == "..") {
            if (!parts.empty()) {
                parts.pop_back();
            }
            continue;
        }
        parts.push_back(part);
    }

    if (parts.empty()) {
        return raw[0] == '/' ? std::string("/") : std::string();
    }

    std::string normalized;
    if (raw[0] == '/') {
        normalized.push_back('/');
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0 || raw[0] == '/') {
            normalized += "/";
        }
        normalized += parts[i];
    }
    return normalized;
}

static const char* handle_redirect(const char* original_path) {
    if (!original_path) {
        return nullptr;
    }

    const char* redirected = redirectPathString(original_path);
    if (!redirected) {
        return original_path;
    }

    const bool unchanged = strcmp(redirected, original_path) == 0;
    std::string sanitized = normalize_redirect_path(redirected);
    char* result = safe_strdup(sanitized.empty() ? original_path : sanitized.c_str());
    free((void*)redirected);

    if (unchanged) {
        free(result);
        return original_path;
    }

    LOGI("Redirect: %s -> %s", original_path, result ? result : "<null>");
    return result;
}

static const char* resolve_redirected_path(const char* path) {
    if (!path) {
        return nullptr;
    }

    if (path[0] != '/') {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd))) {
            char full_path[PATH_MAX];
            snprintf(full_path, sizeof(full_path), "%s/%s", cwd, path);
            const char* redirected = handle_redirect(full_path);
            if (redirected == full_path) {
                return path;
            }
            return redirected;
        }
    }

    const char* redirected = handle_redirect(path);
    return redirected == path ? path : redirected;
}

// ==================== Hook函数实现 ====================

// 1. open()
static int hooked_open(const char* pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    // 如果未初始化，直接调用原始 open
    if (!initialized || !original_open) {
        return original_open(pathname, flags, mode);
    }

    const char* final_path = resolve_redirected_path(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_open(final_path, flags, mode);
        free((void*)final_path);
        return result;
    }

    return original_open(pathname, flags, mode);
}

// 2. openat()
static int hooked_openat(int dirfd, const char* pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    if (!initialized || !original_openat) {
        return original_openat(dirfd, pathname, flags, mode);
    }

    const char* final_path = resolve_redirected_path(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_openat(dirfd, final_path, flags, mode);
        free((void*)final_path);
        return result;
    }

    return original_openat(dirfd, pathname, flags, mode);
}

// 3. open64()
static int hooked_open64(const char* pathname, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, mode_t);
        va_end(args);
    }

    if (!initialized || !original_open64) {
        return original_open64(pathname, flags, mode);
    }

    const char* final_path = resolve_redirected_path(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_open64(final_path, flags, mode);
        free((void*)final_path);
        return result;
    }

    return original_open64(pathname, flags, mode);
}

// 4. fopen()
static FILE* hooked_fopen(const char* pathname, const char* mode) {
    if (!initialized || !original_fopen) {
        return original_fopen(pathname, mode);
    }

    const char* final_path = resolve_redirected_path(pathname);
    if (final_path != pathname && final_path != nullptr) {
        FILE* result = original_fopen(final_path, mode);
        free((void*)final_path);
        return result;
    }

    return original_fopen(pathname, mode);
}

// 5. access()
static int hooked_access(const char* pathname, int mode) {
    if (!initialized || !original_access || !pathname) {
        return original_access ? original_access(pathname, mode) : access(pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_access(final_path, mode);
        free((void*)final_path);
        return result;
    }
    return original_access(pathname, mode);
}

// 6. stat()
static int hooked_stat(const char* pathname, struct stat* buf) {
    if (!initialized || !original_stat || !pathname) {
        return original_stat ? original_stat(pathname, buf) : stat(pathname, buf);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_stat(final_path, buf);
        free((void*)final_path);
        return result;
    }
    return original_stat(pathname, buf);
}

// 7. stat64()
static int hooked_stat64(const char* pathname, struct stat64* buf) {
    if (!initialized || !original_stat64 || !pathname) {
        return original_stat64 ? original_stat64(pathname, buf) : stat64(pathname, buf);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_stat64(final_path, buf);
        free((void*)final_path);
        return result;
    }
    return original_stat64(pathname, buf);
}

// 8. lstat()
static int hooked_lstat(const char* pathname, struct stat* buf) {
    if (!initialized || !original_lstat || !pathname) {
        return original_lstat ? original_lstat(pathname, buf) : lstat(pathname, buf);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_lstat(final_path, buf);
        free((void*)final_path);
        return result;
    }
    return original_lstat(pathname, buf);
}

// 9. unlink()
static int hooked_unlink(const char* pathname) {
    if (!initialized || !original_unlink || !pathname) {
        return original_unlink ? original_unlink(pathname) : unlink(pathname);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_unlink(final_path);
        free((void*)final_path);
        return result;
    }
    return original_unlink(pathname);
}

// 10. unlinkat()
static int hooked_unlinkat(int dirfd, const char* pathname, int flags) {
    if (!initialized || !original_unlinkat || !pathname) {
        return original_unlinkat ? original_unlinkat(dirfd, pathname, flags) : unlinkat(dirfd, pathname, flags);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_unlinkat(dirfd, final_path, flags);
        free((void*)final_path);
        return result;
    }
    return original_unlinkat(dirfd, pathname, flags);
}

// 11. rename()
static int hooked_rename(const char* oldpath, const char* newpath) {
    if (!initialized || !original_rename || !oldpath || !newpath) {
        return original_rename ? original_rename(oldpath, newpath) : rename(oldpath, newpath);
    }

    const char* old_final = handle_redirect(oldpath);
    const char* new_final = handle_redirect(newpath);
    int result = original_rename(old_final != oldpath && old_final != nullptr ? old_final : oldpath,
                                 new_final != newpath && new_final != nullptr ? new_final : newpath);
    if (old_final != oldpath && old_final != nullptr) free((void*)old_final);
    if (new_final != newpath && new_final != nullptr) free((void*)new_final);
    return result;
}

// 12. renameat()
static int hooked_renameat(int olddirfd, const char* oldpath, int newdirfd, const char* newpath) {
    if (!initialized || !original_renameat || !oldpath || !newpath) {
        return original_renameat ? original_renameat(olddirfd, oldpath, newdirfd, newpath)
                                 : renameat(olddirfd, oldpath, newdirfd, newpath);
    }

    const char* old_final = handle_redirect(oldpath);
    const char* new_final = handle_redirect(newpath);
    int result = original_renameat(olddirfd,
                                   old_final != oldpath && old_final != nullptr ? old_final : oldpath,
                                   newdirfd,
                                   new_final != newpath && new_final != nullptr ? new_final : newpath);
    if (old_final != oldpath && old_final != nullptr) free((void*)old_final);
    if (new_final != newpath && new_final != nullptr) free((void*)new_final);
    return result;
}

// 13. mkdir()
static int hooked_mkdir(const char* pathname, mode_t mode) {
    if (!initialized || !original_mkdir || !pathname) {
        return original_mkdir ? original_mkdir(pathname, mode) : mkdir(pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_mkdir(final_path, mode);
        free((void*)final_path);
        return result;
    }
    return original_mkdir(pathname, mode);
}

// 14. mkdirat()
static int hooked_mkdirat(int dirfd, const char* pathname, mode_t mode) {
    if (!initialized || !original_mkdirat || !pathname) {
        return original_mkdirat ? original_mkdirat(dirfd, pathname, mode) : mkdirat(dirfd, pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_mkdirat(dirfd, final_path, mode);
        free((void*)final_path);
        return result;
    }
    return original_mkdirat(dirfd, pathname, mode);
}

// 15. rmdir()
static int hooked_rmdir(const char* pathname) {
    if (!initialized || !original_rmdir || !pathname) {
        return original_rmdir ? original_rmdir(pathname) : rmdir(pathname);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = original_rmdir(final_path);
        free((void*)final_path);
        return result;
    }
    return original_rmdir(pathname);
}

// ==================== 初始化函数 ====================

void init_file_redirect_hooks() {
    if (initialized) {
        LOGI("File redirect hooks already initialized");
        return;
    }
    
    LOGI("Initializing file redirect hooks...");
    
    // 使用 RTLD_DEFAULT 查找符号
    void* open_addr = dlsym(RTLD_DEFAULT, "open");
    void* openat_addr = dlsym(RTLD_DEFAULT, "openat");
    void* open64_addr = dlsym(RTLD_DEFAULT, "open64");
    void* fopen_addr = dlsym(RTLD_DEFAULT, "fopen");
    void* access_addr = dlsym(RTLD_DEFAULT, "access");
    void* stat_addr = dlsym(RTLD_DEFAULT, "stat");
    void* stat64_addr = dlsym(RTLD_DEFAULT, "stat64");
    void* lstat_addr = dlsym(RTLD_DEFAULT, "lstat");
    void* unlink_addr = dlsym(RTLD_DEFAULT, "unlink");
    void* unlinkat_addr = dlsym(RTLD_DEFAULT, "unlinkat");
    void* rename_addr = dlsym(RTLD_DEFAULT, "rename");
    void* renameat_addr = dlsym(RTLD_DEFAULT, "renameat");
    void* mkdir_addr = dlsym(RTLD_DEFAULT, "mkdir");
    void* mkdirat_addr = dlsym(RTLD_DEFAULT, "mkdirat");
    void* rmdir_addr = dlsym(RTLD_DEFAULT, "rmdir");

    // 先保存原始函数指针，再 Hook。
    // 这样即使 Hook 后立刻有其他线程调用，original_xxx 也已经有效。
    original_open = (open_func_t)open_addr;
    original_openat = (openat_func_t)openat_addr;
    original_open64 = (open64_func_t)open64_addr;
    original_fopen = (fopen_func_t)fopen_addr;
    original_access = (access_func_t)access_addr;
    original_stat = (stat_func_t)stat_addr;
    original_stat64 = (stat64_func_t)stat64_addr;
    original_lstat = (lstat_func_t)lstat_addr;
    original_unlink = (unlink_func_t)unlink_addr;
    original_unlinkat = (unlinkat_func_t)unlinkat_addr;
    original_rename = (rename_func_t)rename_addr;
    original_renameat = (renameat_func_t)renameat_addr;
    original_mkdir = (mkdir_func_t)mkdir_addr;
    original_mkdirat = (mkdirat_func_t)mkdirat_addr;
    original_rmdir = (rmdir_func_t)rmdir_addr;

    if (open_addr) {
        int ret = DobbyHook(open_addr, (dobby_dummy_func_t)hooked_open, (dobby_dummy_func_t*)&original_open);
        if (ret == 0) LOGI("Successfully hooked open()"); else LOGE("Failed to hook open(): %d", ret);
    } else LOGE("Failed to find open() symbol");

    if (openat_addr) {
        int ret = DobbyHook(openat_addr, (dobby_dummy_func_t)hooked_openat, (dobby_dummy_func_t*)&original_openat);
        if (ret == 0) LOGI("Successfully hooked openat()"); else LOGE("Failed to hook openat(): %d", ret);
    } else LOGE("Failed to find openat() symbol");

    if (open64_addr) {
        int ret = DobbyHook(open64_addr, (dobby_dummy_func_t)hooked_open64, (dobby_dummy_func_t*)&original_open64);
        if (ret == 0) LOGI("Successfully hooked open64()"); else LOGE("Failed to hook open64(): %d", ret);
    } else LOGE("Failed to find open64() symbol");

    if (fopen_addr) {
        int ret = DobbyHook(fopen_addr, (dobby_dummy_func_t)hooked_fopen, (dobby_dummy_func_t*)&original_fopen);
        if (ret == 0) LOGI("Successfully hooked fopen()"); else LOGE("Failed to hook fopen(): %d", ret);
    } else LOGE("Failed to find fopen() symbol");

    if (access_addr) {
        int ret = DobbyHook(access_addr, (dobby_dummy_func_t)hooked_access, (dobby_dummy_func_t*)&original_access);
        if (ret == 0) LOGI("Successfully hooked access()"); else LOGE("Failed to hook access(): %d", ret);
    } else LOGE("Failed to find access() symbol");

    if (stat_addr) {
        int ret = DobbyHook(stat_addr, (dobby_dummy_func_t)hooked_stat, (dobby_dummy_func_t*)&original_stat);
        if (ret == 0) LOGI("Successfully hooked stat()"); else LOGE("Failed to hook stat(): %d", ret);
    } else LOGE("Failed to find stat() symbol");

    if (stat64_addr) {
        int ret = DobbyHook(stat64_addr, (dobby_dummy_func_t)hooked_stat64, (dobby_dummy_func_t*)&original_stat64);
        if (ret == 0) LOGI("Successfully hooked stat64()"); else LOGE("Failed to hook stat64(): %d", ret);
    } else LOGE("Failed to find stat64() symbol");

    if (lstat_addr) {
        int ret = DobbyHook(lstat_addr, (dobby_dummy_func_t)hooked_lstat, (dobby_dummy_func_t*)&original_lstat);
        if (ret == 0) LOGI("Successfully hooked lstat()"); else LOGE("Failed to hook lstat(): %d", ret);
    } else LOGE("Failed to find lstat() symbol");

    if (unlink_addr) {
        int ret = DobbyHook(unlink_addr, (dobby_dummy_func_t)hooked_unlink, (dobby_dummy_func_t*)&original_unlink);
        if (ret == 0) LOGI("Successfully hooked unlink()"); else LOGE("Failed to hook unlink(): %d", ret);
    } else LOGE("Failed to find unlink() symbol");

    if (unlinkat_addr) {
        int ret = DobbyHook(unlinkat_addr, (dobby_dummy_func_t)hooked_unlinkat, (dobby_dummy_func_t*)&original_unlinkat);
        if (ret == 0) LOGI("Successfully hooked unlinkat()"); else LOGE("Failed to hook unlinkat(): %d", ret);
    } else LOGE("Failed to find unlinkat() symbol");

    if (rename_addr) {
        int ret = DobbyHook(rename_addr, (dobby_dummy_func_t)hooked_rename, (dobby_dummy_func_t*)&original_rename);
        if (ret == 0) LOGI("Successfully hooked rename()"); else LOGE("Failed to hook rename(): %d", ret);
    } else LOGE("Failed to find rename() symbol");

    if (renameat_addr) {
        int ret = DobbyHook(renameat_addr, (dobby_dummy_func_t)hooked_renameat, (dobby_dummy_func_t*)&original_renameat);
        if (ret == 0) LOGI("Successfully hooked renameat()"); else LOGE("Failed to hook renameat(): %d", ret);
    } else LOGE("Failed to find renameat() symbol");

    if (mkdir_addr) {
        int ret = DobbyHook(mkdir_addr, (dobby_dummy_func_t)hooked_mkdir, (dobby_dummy_func_t*)&original_mkdir);
        if (ret == 0) LOGI("Successfully hooked mkdir()"); else LOGE("Failed to hook mkdir(): %d", ret);
    } else LOGE("Failed to find mkdir() symbol");

    if (mkdirat_addr) {
        int ret = DobbyHook(mkdirat_addr, (dobby_dummy_func_t)hooked_mkdirat, (dobby_dummy_func_t*)&original_mkdirat);
        if (ret == 0) LOGI("Successfully hooked mkdirat()"); else LOGE("Failed to hook mkdirat(): %d", ret);
    } else LOGE("Failed to find mkdirat() symbol");

    if (rmdir_addr) {
        int ret = DobbyHook(rmdir_addr, (dobby_dummy_func_t)hooked_rmdir, (dobby_dummy_func_t*)&original_rmdir);
        if (ret == 0) LOGI("Successfully hooked rmdir()"); else LOGE("Failed to hook rmdir(): %d", ret);
    } else LOGE("Failed to find rmdir() symbol");

    initialized = true;
    LOGI("File redirect hooks initialization complete");
}