//
// Created for BlackBox Project
// Memory hiding module to bypass anti-cheat detection
//

#include "MemHider.h"
#include "Log.h"
#include <cstring>
#include <vector>
#include <map>
#include <string>
#include <dlfcn.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#include <android/log.h>

// For PLT hooking - 使用 JniHook 提供的钩子
#include "JniHook/JniHook.h"

#define LOG_TAG "MemHider"
#define LOGD(...) __android_log_print(ANDROID_LOG_DEBUG, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

namespace BlackBox {

// Static members initialization
bool MemHider::isInitialized = false;
bool MemHider::isHiding = false;

// Internal structures for hiding
namespace {
    struct HiddenRange {
        uintptr_t start;
        uintptr_t end;
        std::string description;
    };
    
    struct HiddenPattern {
        std::string pattern;
    };
    
    // Static data for hook functions
    static std::vector<HiddenRange> s_hiddenRanges;
    static std::vector<HiddenPattern> s_hiddenPatterns;
    static std::map<int, bool> s_monitoredFds; // true = is maps file
    
    // Original function pointers
    static FILE* (*s_orig_fopen)(const char* path, const char* mode) = nullptr;
    static int (*s_orig_open)(const char* path, int flags, mode_t mode) = nullptr;
    static ssize_t (*s_orig_read)(int fd, void* buf, size_t count) = nullptr;
    static ssize_t (*s_orig_readlink)(const char* path, char* buf, size_t bufsiz) = nullptr;
    
    // Helper functions (static, not needing class instance)
    bool isMapsPath(const char* path) {
        if (!path) return false;
        return strstr(path, "/proc/") && strstr(path, "/maps");
    }
    
    bool isMapsFd(int fd) {
        auto it = s_monitoredFds.find(fd);
        return it != s_monitoredFds.end() && it->second;
    }
    
    bool shouldHideLine(const char* line) {
        uintptr_t start, end;
        char perms[5] = {0};
        char path[256] = {0};
        
        // Parse maps line
        int matched = sscanf(line, "%lx-%lx %4s %*s %*s %*s %255[^\n]", &start, &end, perms, path);
        if (matched < 3) return false;
        
        // Check if this line contains any of our hidden patterns
        for (const auto& pattern : s_hiddenPatterns) {
            if (strstr(path, pattern.pattern.c_str())) {
                LOGD("Hiding memory region: %s (matches pattern: %s)", path, pattern.pattern.c_str());
                return true;
            }
        }
        
        // Check if this address range is in our hidden ranges
        for (const auto& range : s_hiddenRanges) {
            if (start >= range.start && end <= range.end) {
                LOGD("Hiding memory region: 0x%lx-0x%lx (%s)", start, end, range.description.c_str());
                return true;
            }
        }
        
        return false;
    }
    
    // Hooked functions
    FILE* hk_fopen(const char* path, const char* mode) {
        if (!BlackBox::MemHider::isHidingActive()) return s_orig_fopen(path, mode);
        
        FILE* result = s_orig_fopen(path, mode);
        if (result && isMapsPath(path)) {
            s_monitoredFds[fileno(result)] = true;
        }
        return result;
    }
    
    int hk_open(const char* path, int flags, mode_t mode) {
        if (!BlackBox::MemHider::isHidingActive()) return s_orig_open(path, flags, mode);
        
        int fd = s_orig_open(path, flags, mode);
        if (fd >= 0 && isMapsPath(path)) {
            s_monitoredFds[fd] = true;
        }
        return fd;
    }
    
    ssize_t hk_read(int fd, void* buf, size_t count) {
        if (!BlackBox::MemHider::isHidingActive()) return s_orig_read(fd, buf, count);
        
        ssize_t result = s_orig_read(fd, buf, count);
        
        // If this is a monitored maps file, filter the content
        if (isMapsFd(fd) && result > 0) {
            std::string content(static_cast<char*>(buf), result);
            std::string filtered;
            
            size_t pos = 0;
            size_t newlinePos;
            while ((newlinePos = content.find('\n', pos)) != std::string::npos) {
                std::string line = content.substr(pos, newlinePos - pos);
                if (!shouldHideLine(line.c_str())) {
                    filtered += line + "\n";
                }
                pos = newlinePos + 1;
            }
            // Handle last line if no trailing newline
            if (pos < content.length()) {
                std::string line = content.substr(pos);
                if (!shouldHideLine(line.c_str())) {
                    filtered += line;
                }
            }
            
            if (filtered.length() != content.length()) {
                // Copy filtered content back to buffer
                memcpy(buf, filtered.c_str(), std::min(filtered.length(), static_cast<size_t>(count)));
                result = filtered.length();
            }
        }
        
        return result;
    }
    
    ssize_t hk_readlink(const char* path, char* buf, size_t bufsiz) {
        if (!BlackBox::MemHider::isHidingActive()) return s_orig_readlink(path, buf, bufsiz);
        
        ssize_t result = s_orig_readlink(path, buf, bufsiz);
        return result;
    }
    
    // 使用更可靠的 dlsym + 内存搜索方法
    #include <link.h>
    #include <elf.h>
    
    // 通过 /proc/self/maps 查找目标库的基址
    uintptr_t findLibraryBase(const char* library_name) {
        FILE* maps = fopen("/proc/self/maps", "r");
        if (!maps) return 0;
        
        char line[512];
        uintptr_t base = 0;
        char path[256];
        
        while (fgets(line, sizeof(line), maps)) {
            uintptr_t start, end;
            char perms[5];
            if (sscanf(line, "%lx-%lx %4s %*x %*s %*d %255s", &start, &end, perms, path) >= 4) {
                if (strstr(path, library_name) && perms[0] == 'r' && perms[2] == 'x') {
                    base = start;
                    break;
                }
            }
        }
        
        fclose(maps);
        return base;
    }
    
    // 通过解析 dynamic 段找到 GOT 表
    void* findGotAddressSimple(const char* symbol) {
        // 获取 libc.so 的基址
        uintptr_t libc_base = findLibraryBase("libc.so");
        if (!libc_base) {
            LOGE("Failed to find libc.so base");
            return nullptr;
        }
        
        LOGD("libc.so base: 0x%lx", libc_base);
        
        // 获取目标函数的实际地址
        void* func_addr = dlsym(RTLD_NEXT, symbol);
        if (!func_addr) {
            LOGE("dlsym failed for %s", symbol);
            return nullptr;
        }
        
        LOGD("%s address: %p", symbol, func_addr);
        
        // 读取 /proc/self/maps 找到所有可读写的内存区域（GOT 表通常在可读写段）
        FILE* maps = fopen("/proc/self/maps", "r");
        if (!maps) return nullptr;
        
        char line[512];
        uintptr_t got_addr = 0;
        uintptr_t page_size = sysconf(_SC_PAGESIZE);
        
        while (fgets(line, sizeof(line), maps)) {
            uintptr_t start, end;
            char perms[5];
            if (sscanf(line, "%lx-%lx %4s", &start, &end, perms) >= 3) {
                // GOT 表通常是可读写的（rw）
                if (perms[0] == 'r' && perms[1] == 'w' && perms[2] != 'x') {
                    // 在这个内存区域中搜索函数指针
                    uintptr_t current = start;
                    while (current < end - sizeof(void*)) {
                        void** ptr = (void**)current;
                        if (*ptr == func_addr) {
                            got_addr = current;
                            break;
                        }
                        current += sizeof(void*);
                    }
                    if (got_addr) break;
                }
            }
        }
        
        fclose(maps);
        
        if (got_addr) {
            LOGD("Found GOT entry for %s at 0x%lx", symbol, got_addr);
        } else {
            LOGD("Could not find GOT entry for %s via memory search, trying alternative...", symbol);
            
            // 备选方案：使用 dlopen/dlsym 获取函数地址，然后在附近搜索
            void* handle = dlopen("libc.so", RTLD_LAZY);
            if (handle) {
                void* target = dlsym(handle, symbol);
                LOGD("Target from libc.so: %p", target);
                dlclose(handle);
            }
        }
        
        return (void*)got_addr;
    }
    
    // 备选 hook 方法：直接 inline hook（修改函数开头）
    // 如果 GOT hook 失败，可以使用这个方法
    void inlineHook(const char* symbol, void* hook_func, void** orig_func) {
        void* target = dlsym(RTLD_NEXT, symbol);
        if (!target) {
            LOGE("dlsym failed for %s", symbol);
            return;
        }
        
        LOGD("Attempting inline hook for %s at %p", symbol, target);
        
        // 保存原始函数指针
        if (orig_func) {
            *orig_func = target;
        }
        
        // ARM64 下最简单的 inline hook 是使用 trampoline
        // 但由于实现复杂，这里先用 GOT hook 的备选搜索方法
        void* got_addr = findGotAddressSimple(symbol);
        if (got_addr) {
            // 修改内存页权限
            size_t page_size = sysconf(_SC_PAGESIZE);
            uintptr_t page_start = reinterpret_cast<uintptr_t>(got_addr) & ~(page_size - 1);
            mprotect(reinterpret_cast<void*>(page_start), page_size, PROT_READ | PROT_WRITE);
            
            // 保存原始值并替换
            void** got_entry = (void**)got_addr;
            *orig_func = *got_entry;
            *got_entry = hook_func;
            
            // 恢复权限
            mprotect(reinterpret_cast<void*>(page_start), page_size, PROT_READ);
            
            LOGD("Hooked %s at GOT entry %p -> %p (original: %p)",
                 symbol, got_addr, hook_func, *orig_func);
        } else {
            LOGE("Failed to hook %s", symbol);
        }
    }
    

    void initHooks() {
        // 获取原始函数指针
        s_orig_fopen = (FILE* (*)(const char*, const char*))dlsym(RTLD_NEXT, "fopen");
        s_orig_open = (int (*)(const char*, int, mode_t))dlsym(RTLD_NEXT, "open");
        s_orig_read = (ssize_t (*)(int, void*, size_t))dlsym(RTLD_NEXT, "read");
        s_orig_readlink = (ssize_t (*)(const char*, char*, size_t))dlsym(RTLD_NEXT, "readlink");
        
        if (s_orig_fopen && s_orig_open && s_orig_read && s_orig_readlink) {
            LOGD("Got original function pointers, installing inline hooks...");
            
            // 使用 inline hook 方法（已在代码中实现）
            inlineHook("fopen", (void*)hk_fopen, (void**)&s_orig_fopen);
            inlineHook("open", (void*)hk_open, (void**)&s_orig_open);
            inlineHook("read", (void*)hk_read, (void**)&s_orig_read);
            inlineHook("readlink", (void*)hk_readlink, (void**)&s_orig_readlink);
            
            LOGD("Memory hiding hooks installed");
        } else {
            LOGE("Failed to get original function pointers");
        }
    }
}

// Public methods implementation
void BlackBox::MemHider::initialize() {
    if (isInitialized) return;
    
    LOGD("Initializing MemHider");
    isInitialized = true;
    
    // Add default patterns for PineCore and libart
    addHiddenPattern("libart.so");
    addHiddenPattern("pine");
    addHiddenPattern("[anon:pine");
    addHiddenPattern("codes?");
    
    // We don't start hiding automatically
    isHiding = false;
}

void BlackBox::MemHider::startHiding() {
    if (!isInitialized) {
        initialize();
    }
    
    if (!isHiding) {
        LOGD("Starting memory hiding");
        isHiding = true;
        
        // Install hooks if not already done
        static bool hooksInstalled = false;
        if (!hooksInstalled) {
            initHooks();
            hooksInstalled = true;
        }
    }
}

void BlackBox::MemHider::stopHiding() {
    if (isHiding) {
        LOGD("Stopping memory hiding");
        isHiding = false;
        s_monitoredFds.clear();
    }
}

void BlackBox::MemHider::addHiddenRange(uintptr_t start, uintptr_t end, const char* description) {
    HiddenRange range = {start, end, description ? description : "hidden"};
    s_hiddenRanges.push_back(range);
    LOGD("Added hidden range: 0x%lx-0x%lx (%s)", start, end, description);
}

void BlackBox::MemHider::addHiddenPattern(const char* pattern) {
    if (!pattern) return;
    
    HiddenPattern hp = {pattern};
    s_hiddenPatterns.push_back(hp);
    LOGD("Added hidden pattern: %s", pattern);
}

bool BlackBox::MemHider::shouldHide(uintptr_t start, uintptr_t end) {
    for (const auto& range : s_hiddenRanges) {
        if (start >= range.start && end <= range.end) {
            return true;
        }
    }
    return false;
}

// JNI interface
extern "C" {

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_newhook_MemHider_nativeInitialize(JNIEnv* env, jobject thiz) {
    BlackBox::MemHider::initialize();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_newhook_MemHider_nativeStartHiding(JNIEnv* env, jobject thiz) {
    BlackBox::MemHider::startHiding();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_newhook_MemHider_nativeStopHiding(JNIEnv* env, jobject thiz) {
    BlackBox::MemHider::stopHiding();
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_newhook_MemHider_nativeAddHiddenPattern(JNIEnv* env, jobject thiz, jstring pattern) {
    if (!pattern) return;
    const char* patternStr = env->GetStringUTFChars(pattern, nullptr);
    BlackBox::MemHider::addHiddenPattern(patternStr);
    env->ReleaseStringUTFChars(pattern, patternStr);
}

JNIEXPORT void JNICALL
Java_xin_micro_blackbox_client_newhook_MemHider_nativeAddHiddenRange(JNIEnv* env, jobject thiz,
                                                                     jlong start, jlong end, jstring description) {
    const char* descStr = description ? env->GetStringUTFChars(description, nullptr) : nullptr;
    BlackBox::MemHider::addHiddenRange(static_cast<uintptr_t>(start), static_cast<uintptr_t>(end), descStr);
    if (descStr) env->ReleaseStringUTFChars(description, descStr);
}

} // extern "C"

} // namespace BlackBox
