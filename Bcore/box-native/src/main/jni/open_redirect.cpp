#include "open_redirect.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <cstring>
#include <unistd.h>
#include <fcntl.h>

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

// 统一的重定向处理函数
static const char* handle_redirect(const char* original_path) {
    if (!original_path) return nullptr;
    
    // 调用外部重定向函数
    const char* redirected = redirectPathString(original_path);
    
    // 如果返回的路径与原路径不同，说明需要重定向
    if (redirected && strcmp(redirected, original_path) != 0) {
        LOGI("Redirect: %s -> %s", original_path, redirected);
        return redirected;
    }
    
    // 不需要重定向，返回原路径
    return original_path;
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
    
    // 处理相对路径：如果路径是相对的，需要特殊处理
    const char* final_path = pathname;
    bool need_free = false;
    
    if (pathname && pathname[0] != '/') {
        // 相对路径，获取当前工作目录
        char cwd[PATH_MAX];
        if (getcwd(cwd, sizeof(cwd))) {
            char full_path[PATH_MAX];
            snprintf(full_path, sizeof(full_path), "%s/%s", cwd, pathname);
            final_path = handle_redirect(full_path);
            if (final_path != full_path) {
                need_free = true;
            }
        }
    } else {
        final_path = handle_redirect(pathname);
    }
    
    if (final_path != pathname && final_path != nullptr) {
        // 路径被重定向
        mode_t mode = 0;
        if (flags & O_CREAT) {
            va_list args;
            va_start(args, flags);
            mode = va_arg(args, mode_t);
            va_end(args);
        }
        
        int result = original_openat(dirfd, final_path, flags, mode);
        
        if (need_free && final_path != pathname) {
            free((void*)final_path);
        }
        
        return result;
    }
    
    // 不重定向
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
    if (final_path != pathname) {
        FILE* result = original_fopen(final_path, mode);
        
        if (final_path != pathname) {
            free((void*)final_path);
        }
        
        return result;
    }
    
    return original_fopen(pathname, mode);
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
    
    // 这里需要包含 Dobby.h
    // #include "dobby.h"
    
    // Hook open
    if (open_addr) {
        int ret = DobbyHook(open_addr, 
                           (dobby_dummy_func_t)hooked_open,
                           (dobby_dummy_func_t*)&original_open);
        if (ret == 0) {
            LOGI("Successfully hooked open()");
        } else {
            LOGE("Failed to hook open(): %d", ret);
        }
    } else {
        LOGE("Failed to find open() symbol");
    }
    
    // Hook openat
    if (openat_addr) {
        int ret = DobbyHook(openat_addr,
                           (dobby_dummy_func_t)hooked_openat,
                           (dobby_dummy_func_t*)&original_openat);
        if (ret == 0) {
            LOGI("Successfully hooked openat()");
        } else {
            LOGE("Failed to hook openat(): %d", ret);
        }
    } else {
        LOGE("Failed to find openat() symbol");
    }
    
    // Hook open64
    if (open64_addr) {
        int ret = DobbyHook(open64_addr,
                           (dobby_dummy_func_t)hooked_open64,
                           (dobby_dummy_func_t*)&original_open64);
        if (ret == 0) {
            LOGI("Successfully hooked open64()");
        } else {
            LOGE("Failed to hook open64(): %d", ret);
        }
    } else {
        LOGE("Failed to find open64() symbol");
    }
    
    // Hook fopen
    if (fopen_addr) {
        int ret = DobbyHook(fopen_addr,
                           (dobby_dummy_func_t)hooked_fopen,
                           (dobby_dummy_func_t*)&original_fopen);
        if (ret == 0) {
            LOGI("Successfully hooked fopen()");
        } else {
            LOGE("Failed to hook fopen(): %d", ret);
        }
    } else {
        LOGE("Failed to find fopen() symbol");
    }
    
    initialized = true;
    LOGI("File redirect hooks initialization complete");
}