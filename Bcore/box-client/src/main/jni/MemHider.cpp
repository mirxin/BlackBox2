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
    
    // 简单的 PLT hook 实现 - 直接修改 GOT/PLT 表
    // 注意：这是一个简化的实现，实际项目中可能需要更完善的 hook 框架
    #include <link.h>
    #include <elf.h>
    
    // 查找并替换 GOT 表中的函数指针
    void* findGotAddress(const char* symbol) {
        Dl_info info;
        if (dladdr((void*)findGotAddress, &info) == 0) return nullptr;
        
        ElfW(Addr) base = reinterpret_cast<ElfW(Addr)>(info.dli_fbase);
        ElfW(Ehdr)* ehdr = reinterpret_cast<ElfW(Ehdr)*>(base);
        
        // 遍历程序头找到 DYNAMIC 段
        ElfW(Phdr)* phdr = reinterpret_cast<ElfW(Phdr)*>(base + ehdr->e_phoff);
        ElfW(Dyn)* dyn = nullptr;
        for (int i = 0; i < ehdr->e_phnum; i++) {
            if (phdr[i].p_type == PT_DYNAMIC) {
                dyn = reinterpret_cast<ElfW(Dyn)*>(base + phdr[i].p_vaddr);
                break;
            }
        }
        
        if (!dyn) return nullptr;
        
        // 遍历 DYNAMIC 段找到 JMPREL 和 SYMTAB 等信息
        ElfW(Rel)* jmprel = nullptr;
        ElfW(Rela)* jmprela = nullptr;
        size_t jmprel_size = 0;
        ElfW(Sym)* symtab = nullptr;
        const char* strtab = nullptr;
        
        for (ElfW(Dyn)* d = dyn; d->d_tag != DT_NULL; d++) {
            switch (d->d_tag) {
                case DT_JMPREL:
                    jmprel = reinterpret_cast<ElfW(Rel)*>(base + d->d_un.d_ptr);
                    break;
                case DT_PLTRELSZ:
                    jmprel_size = d->d_un.d_val;
                    break;
                case DT_SYMTAB:
                    symtab = reinterpret_cast<ElfW(Sym)*>(base + d->d_un.d_ptr);
                    break;
                case DT_STRTAB:
                    strtab = reinterpret_cast<const char*>(base + d->d_un.d_ptr);
                    break;
                case DT_PLTREL:
                    // 如果 DT_PLTREL 是 DT_RELA，则使用 rela 格式
                    if (d->d_un.d_val == DT_RELA) {
                        jmprel = nullptr;
                    }
                    break;
            }
        }
        
        if (!jmprel || !symtab || !strtab) return nullptr;
        
        // 遍历重定位表找到目标符号
        int rel_count = jmprel_size / sizeof(ElfW(Rel));
        for (int i = 0; i < rel_count; i++) {
            ElfW(Rel)* rel = &jmprel[i];
            // 直接使用 ELF64_R_SYM 而不是未定义的宏
            int sym_idx = ELF64_R_SYM(rel->r_info);
            ElfW(Sym)* sym = &symtab[sym_idx];
            const char* sym_name = strtab + sym->st_name;
            
            if (strcmp(sym_name, symbol) == 0) {
                // 找到目标符号的 GOT 表项地址
                return reinterpret_cast<void*>(base + rel->r_offset);
            }
        }
        
        return nullptr;
    }
    
    // 简单的 hook 函数 - 直接修改 GOT 表
    void hookGot(const char* symbol, void* hook_func, void** orig_func) {
        void* got_addr = findGotAddress(symbol);
        if (!got_addr) {
            LOGE("Failed to find GOT address for %s", symbol);
            return;
        }
        
        // 保存原始函数指针
        if (orig_func) {
            *orig_func = *(void**)got_addr;
        }
        
        // 修改内存页权限
        size_t page_size = sysconf(_SC_PAGESIZE);
        uintptr_t page_start = reinterpret_cast<uintptr_t>(got_addr) & ~(page_size - 1);
        mprotect(reinterpret_cast<void*>(page_start), page_size, PROT_READ | PROT_WRITE | PROT_EXEC);
        
        // 替换为 hook 函数
        *(void**)got_addr = hook_func;
        
        // 恢复权限
        mprotect(reinterpret_cast<void*>(page_start), page_size, PROT_READ | PROT_EXEC);
        
        LOGD("Hooked %s at GOT entry %p -> %p", symbol, got_addr, hook_func);
    }

    void initHooks() {
        // 获取原始函数指针
        s_orig_fopen = (FILE* (*)(const char*, const char*))dlsym(RTLD_NEXT, "fopen");
        s_orig_open = (int (*)(const char*, int, mode_t))dlsym(RTLD_NEXT, "open");
        s_orig_read = (ssize_t (*)(int, void*, size_t))dlsym(RTLD_NEXT, "read");
        s_orig_readlink = (ssize_t (*)(const char*, char*, size_t))dlsym(RTLD_NEXT, "readlink");
        
        if (s_orig_fopen && s_orig_open && s_orig_read) {
            LOGD("Got original function pointers, installing GOT hooks...");
            
            // 使用 GOT hook 方法
            hookGot("fopen", (void*)hk_fopen, (void**)&s_orig_fopen);
            hookGot("open", (void*)hk_open, (void**)&s_orig_open);
            hookGot("read", (void*)hk_read, (void**)&s_orig_read);
            hookGot("readlink", (void*)hk_readlink, (void**)&s_orig_readlink);
            
            LOGD("Memory hiding hooks installed successfully");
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
