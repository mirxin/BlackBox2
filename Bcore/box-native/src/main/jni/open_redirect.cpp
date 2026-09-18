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

// 原始函数指针
static open_func_t original_open = nullptr;
static openat_func_t original_openat = nullptr;
static open64_func_t original_open64 = nullptr;
static fopen_func_t original_fopen = nullptr;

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

// 统一的重定向处理函数
static const char* handle_redirect(const char* original_path) {
    if (!original_path) return nullptr;

    const char* redirected = redirectPathString(original_path);
    if (!redirected) {
        return original_path;
    }

    if (strcmp(redirected, original_path) == 0) {
        return original_path;
    }

    std::string sanitized = normalize_redirect_path(redirected);
    char* result = safe_strdup(sanitized.empty() ? original_path : sanitized.c_str());
    if (redirected != original_path) {
        free((void*)redirected);
    }

    LOGI("Redirect: %s -> %s", original_path, result ? result : "<null>");
    return result;
}

// ==================== Hook函数实现 ====================

// 1. open()
static int hooked_open(const char* pathname, int flags, ...) {
    if (!initialized || !original_open) {
        // 如果未初始化或原始函数指针为空，直接调用系统open
        return open(pathname, flags);
    }
    
    // 处理重定向
    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname) {
        // 路径被重定向，需要处理可变参数中的mode
        mode_t mode = 0;
        if (flags & O_CREAT) {
            va_list args;
            va_start(args, flags);
            mode = va_arg(args, mode_t);
            va_end(args);
        }
        
        // 调用原始open函数，但使用重定向后的路径
        int result = original_open(final_path, flags, mode);
        
        // 如果重定向路径是动态分配的，需要释放
        if (final_path != pathname) {
            free((void*)final_path);
        }
        
        return result;
    }
    
    // 不重定向，直接调用原始函数
    // 需要传递可变参数
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode_t mode = va_arg(args, mode_t);
        va_end(args);
        return original_open(pathname, flags, mode);
    } else {
        return original_open(pathname, flags);
    }
}

// 2. openat()
static int hooked_openat(int dirfd, const char* pathname, int flags, ...) {
    if (!initialized || !original_openat) {
        return openat(dirfd, pathname, flags);
    }

    const char* final_path = pathname;
    bool need_free = false;

    if (pathname && pathname[0] != '/') {
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd))) {
            char full_path[PATH_MAX];
            snprintf(full_path, sizeof(full_path), "%s/%s", cwd, pathname);
            final_path = handle_redirect(full_path);
            need_free = final_path != full_path && final_path != nullptr;
        }
    } else {
        final_path = handle_redirect(pathname);
        need_free = final_path != pathname && final_path != nullptr;
    }

    if (final_path != pathname && final_path != nullptr) {
        mode_t mode = 0;
        if (flags & O_CREAT) {
            va_list args;
            va_start(args, flags);
            mode = va_arg(args, mode_t);
            va_end(args);
        }

        int result = original_openat(dirfd, final_path, flags, mode);
        if (need_free) {
            free((void*)final_path);
        }
        return result;
    }

    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode_t mode = va_arg(args, mode_t);
        va_end(args);
        return original_openat(dirfd, pathname, flags, mode);
    } else {
        return original_openat(dirfd, pathname, flags);
    }
}

// 3. open64()
static int hooked_open64(const char* pathname, int flags, ...) {
    if (!initialized || !original_open64) {
        return open64(pathname, flags);
    }
    
    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname) {
        mode_t mode = 0;
        if (flags & O_CREAT) {
            va_list args;
            va_start(args, flags);
            mode = va_arg(args, mode_t);
            va_end(args);
        }
        
        int result = original_open64(final_path, flags, mode);
        
        if (final_path != pathname) {
            free((void*)final_path);
        }
        
        return result;
    }
    
    if (flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode_t mode = va_arg(args, mode_t);
        va_end(args);
        return original_open64(pathname, flags, mode);
    } else {
        return original_open64(pathname, flags);
    }
}

// 4. fopen()
static FILE* hooked_fopen(const char* pathname, const char* mode) {
    if (!initialized || !original_fopen) {
        return fopen(pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        FILE* result = original_fopen(final_path, mode);
        free((void*)final_path);
        return result;
    }

    return original_fopen(pathname, mode);
}

static FILE* hooked_fopen64(const char* pathname, const char* mode) {
    if (!initialized || !original_fopen) {
        return fopen64(pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        FILE* result = fopen64(final_path, mode);
        free((void*)final_path);
        return result;
    }
    return fopen64(pathname, mode);
}

static int hooked_access(const char* pathname, int mode) {
    if (!initialized || !pathname) {
        return access(pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = access(final_path, mode);
        free((void*)final_path);
        return result;
    }
    return access(pathname, mode);
}

static int hooked_stat(const char* pathname, struct stat* buf) {
    if (!initialized || !pathname) {
        return stat(pathname, buf);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = stat(final_path, buf);
        free((void*)final_path);
        return result;
    }
    return stat(pathname, buf);
}

static int hooked_stat64(const char* pathname, struct stat64* buf) {
    if (!initialized || !pathname) {
        return stat64(pathname, buf);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = stat64(final_path, buf);
        free((void*)final_path);
        return result;
    }
    return stat64(pathname, buf);
}

static int hooked_lstat(const char* pathname, struct stat* buf) {
    if (!initialized || !pathname) {
        return lstat(pathname, buf);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = lstat(final_path, buf);
        free((void*)final_path);
        return result;
    }
    return lstat(pathname, buf);
}

static int hooked_unlink(const char* pathname) {
    if (!initialized || !pathname) {
        return unlink(pathname);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = unlink(final_path);
        free((void*)final_path);
        return result;
    }
    return unlink(pathname);
}

static int hooked_unlinkat(int dirfd, const char* pathname, int flags) {
    if (!initialized || !pathname) {
        return unlinkat(dirfd, pathname, flags);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = unlinkat(dirfd, final_path, flags);
        free((void*)final_path);
        return result;
    }
    return unlinkat(dirfd, pathname, flags);
}

static int hooked_rename(const char* oldpath, const char* newpath) {
    if (!initialized || !oldpath || !newpath) {
        return rename(oldpath, newpath);
    }

    const char* old_final = handle_redirect(oldpath);
    const char* new_final = handle_redirect(newpath);
    int result = rename(old_final != oldpath && old_final != nullptr ? old_final : oldpath,
                        new_final != newpath && new_final != nullptr ? new_final : newpath);
    if (old_final != oldpath && old_final != nullptr) free((void*)old_final);
    if (new_final != newpath && new_final != nullptr) free((void*)new_final);
    return result;
}

static int hooked_renameat(int olddirfd, const char* oldpath, int newdirfd, const char* newpath) {
    if (!initialized || !oldpath || !newpath) {
        return renameat(olddirfd, oldpath, newdirfd, newpath);
    }

    const char* old_final = handle_redirect(oldpath);
    const char* new_final = handle_redirect(newpath);
    int result = renameat(olddirfd,
                          old_final != oldpath && old_final != nullptr ? old_final : oldpath,
                          newdirfd,
                          new_final != newpath && new_final != nullptr ? new_final : newpath);
    if (old_final != oldpath && old_final != nullptr) free((void*)old_final);
    if (new_final != newpath && new_final != nullptr) free((void*)new_final);
    return result;
}

static int hooked_mkdir(const char* pathname, mode_t mode) {
    if (!initialized || !pathname) {
        return mkdir(pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = mkdir(final_path, mode);
        free((void*)final_path);
        return result;
    }
    return mkdir(pathname, mode);
}

static int hooked_mkdirat(int dirfd, const char* pathname, mode_t mode) {
    if (!initialized || !pathname) {
        return mkdirat(dirfd, pathname, mode);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = mkdirat(dirfd, final_path, mode);
        free((void*)final_path);
        return result;
    }
    return mkdirat(dirfd, pathname, mode);
}

static int hooked_rmdir(const char* pathname) {
    if (!initialized || !pathname) {
        return rmdir(pathname);
    }

    const char* final_path = handle_redirect(pathname);
    if (final_path != pathname && final_path != nullptr) {
        int result = rmdir(final_path);
        free((void*)final_path);
        return result;
    }
    return rmdir(pathname);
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
    void* fopen64_addr = dlsym(RTLD_DEFAULT, "fopen64");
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

    if (fopen64_addr) {
        int ret = DobbyHook(fopen64_addr, (dobby_dummy_func_t)hooked_fopen64, nullptr);
        if (ret == 0) LOGI("Successfully hooked fopen64()"); else LOGE("Failed to hook fopen64(): %d", ret);
    } else LOGE("Failed to find fopen64() symbol");

    if (access_addr) {
        int ret = DobbyHook(access_addr, (dobby_dummy_func_t)hooked_access, nullptr);
        if (ret == 0) LOGI("Successfully hooked access()"); else LOGE("Failed to hook access(): %d", ret);
    } else LOGE("Failed to find access() symbol");

    if (stat_addr) {
        int ret = DobbyHook(stat_addr, (dobby_dummy_func_t)hooked_stat, nullptr);
        if (ret == 0) LOGI("Successfully hooked stat()"); else LOGE("Failed to hook stat(): %d", ret);
    } else LOGE("Failed to find stat() symbol");

    if (stat64_addr) {
        int ret = DobbyHook(stat64_addr, (dobby_dummy_func_t)hooked_stat64, nullptr);
        if (ret == 0) LOGI("Successfully hooked stat64()"); else LOGE("Failed to hook stat64(): %d", ret);
    } else LOGE("Failed to find stat64() symbol");

    if (lstat_addr) {
        int ret = DobbyHook(lstat_addr, (dobby_dummy_func_t)hooked_lstat, nullptr);
        if (ret == 0) LOGI("Successfully hooked lstat()"); else LOGE("Failed to hook lstat(): %d", ret);
    } else LOGE("Failed to find lstat() symbol");

    if (unlink_addr) {
        int ret = DobbyHook(unlink_addr, (dobby_dummy_func_t)hooked_unlink, nullptr);
        if (ret == 0) LOGI("Successfully hooked unlink()"); else LOGE("Failed to hook unlink(): %d", ret);
    } else LOGE("Failed to find unlink() symbol");

    if (unlinkat_addr) {
        int ret = DobbyHook(unlinkat_addr, (dobby_dummy_func_t)hooked_unlinkat, nullptr);
        if (ret == 0) LOGI("Successfully hooked unlinkat()"); else LOGE("Failed to hook unlinkat(): %d", ret);
    } else LOGE("Failed to find unlinkat() symbol");

    if (rename_addr) {
        int ret = DobbyHook(rename_addr, (dobby_dummy_func_t)hooked_rename, nullptr);
        if (ret == 0) LOGI("Successfully hooked rename()"); else LOGE("Failed to hook rename(): %d", ret);
    } else LOGE("Failed to find rename() symbol");

    if (renameat_addr) {
        int ret = DobbyHook(renameat_addr, (dobby_dummy_func_t)hooked_renameat, nullptr);
        if (ret == 0) LOGI("Successfully hooked renameat()"); else LOGE("Failed to hook renameat(): %d", ret);
    } else LOGE("Failed to find renameat() symbol");

    if (mkdir_addr) {
        int ret = DobbyHook(mkdir_addr, (dobby_dummy_func_t)hooked_mkdir, nullptr);
        if (ret == 0) LOGI("Successfully hooked mkdir()"); else LOGE("Failed to hook mkdir(): %d", ret);
    } else LOGE("Failed to find mkdir() symbol");

    if (mkdirat_addr) {
        int ret = DobbyHook(mkdirat_addr, (dobby_dummy_func_t)hooked_mkdirat, nullptr);
        if (ret == 0) LOGI("Successfully hooked mkdirat()"); else LOGE("Failed to hook mkdirat(): %d", ret);
    } else LOGE("Failed to find mkdirat() symbol");

    if (rmdir_addr) {
        int ret = DobbyHook(rmdir_addr, (dobby_dummy_func_t)hooked_rmdir, nullptr);
        if (ret == 0) LOGI("Successfully hooked rmdir()"); else LOGE("Failed to hook rmdir(): %d", ret);
    } else LOGE("Failed to find rmdir() symbol");

    initialized = true;
    LOGI("File redirect hooks initialization complete");
}