#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include <sys/mman.h>
#include <sys/syscall.h>

#include <dobby.h>

#include "../hook/hook_slot.h"
#include "../log.h"
#include "BinarySyscallFinder.h"
#include "syscall_hook.h"
#include "syscall_scan.h"

namespace {

// ---------------------------------------------------------------------------
// 状态
// ---------------------------------------------------------------------------

// 保护 g_hooked_sites。
std::mutex g_hook_mutex;

// 保护安装过程与 g_original_*。
std::mutex g_install_mutex;

// 已经 instrument 过的 svc #0 指令地址 -> 来源（so 路径 / main executable）。
std::unordered_map<void *, std::string> g_hooked_sites;

bool g_loader_hooks_installed = false;
int g_loader_hooks_count = 0;

using DlopenFunction = void *(*)(const char *, int);
using AndroidDlopenExtFunction = void *(*)(const char *, int, const void *);

DlopenFunction g_original_dlopen = nullptr;
AndroidDlopenExtFunction g_original_android_dlopen_ext = nullptr;

// ---------------------------------------------------------------------------
// syscall 扫描 visitor
// ---------------------------------------------------------------------------

// Dobby instrumentation 回调（svc #0 命中时进入），定义见下方。
void on_syscall_instruction(void *address, DobbyRegisterContext *context);

// 安装 Dobby instrumentation 的 visitor。
bool hook_syscall_site(const char *source, int syscall_number, void *site) {
    if (site == nullptr) {
        return true;
    }

    {
        std::lock_guard<std::mutex> lock(g_hook_mutex);

        if (g_hooked_sites.find(site) != g_hooked_sites.end()) {
            return true;  // 同一个 svc 可能被多个 map / 多次 dlopen 命中
        }

        g_hooked_sites.emplace(site, source != nullptr ? source : "");
    }

    const int result = DobbyInstrument(site, on_syscall_instruction);

    if (result != RT_SUCCESS) {
        {
            std::lock_guard<std::mutex> lock(g_hook_mutex);
            g_hooked_sites.erase(site);
        }

        LOGW("syscall hook: unable to instrument %s at %p (syscall #%d) result=%d",
             source != nullptr ? source : "?", site, syscall_number, result);

        return true;
    }

    LOGD("syscall hook: instrumented %s at %p (static syscall #%d)",
         source != nullptr ? source : "?", site, syscall_number);

    return true;
}

// 只发现、不 hook 的 visitor（mprotect 增加执行权限时用）。
bool observe_syscall_site(const char *source, int syscall_number, void *site) {
    LOGW("syscall scan (mprotect, not hooked): %s at %p static_num=%d",
         source != nullptr ? source : "?", site, syscall_number);
    return true;
}

// ---------------------------------------------------------------------------
// mprotect
// ---------------------------------------------------------------------------

thread_local bool g_in_mprotect_scan = false;

using MprotectFunction = int (*)(void *, size_t, int);

MprotectFunction g_original_mprotect = nullptr;

// mprotect 增加执行权限前扫描目标区间（只发现、不 hook）。
//
// 两条入口共用：
//   - svc #0 instrumentation（应用 so / 直接启动 ELF 里的静态 syscall）；
//   - libc mprotect 符号 hook（走 PLT 调用的常规路径）。
void scan_before_exec_grant(const char *origin, uintptr_t target, size_t length, int prot) {
    // 只关心“增加执行权限”的 mprotect。
    if ((prot & PROT_EXEC) == 0) {
        return;
    }

    if (target == 0 || length == 0 || g_in_mprotect_scan) {
        return;
    }

    if (!box::syscall::is_all_executive_mem_syscall_hook_enabled()) {
        return;
    }

    box::syscall::MemoryRangeState state;
    if (!box::syscall::query_memory_range(target, length, &state)) {
        LOGW("syscall hook: %s: unable to query [%p, %p)", origin,
             reinterpret_cast<void *>(target),
             reinterpret_cast<void *>(target + length));
        return;
    }

    if (!state.fully_mapped || state.all_executable) {
        return;  // 不是增加执行权限（或地址非法，交给内核报错）
    }

    if (!state.all_readable) {
        // 目标区间当前不可读，扫描会 fault；等它真正可读之后再处理。
        LOGW("syscall hook: %s: skip scan of unreadable range [%p, %p) +X", origin,
             reinterpret_cast<void *>(target),
             reinterpret_cast<void *>(target + length));
        return;
    }

    g_in_mprotect_scan = true;

    const int found = box::syscall::scan_memory_range("mprotect", target,
                                                      target + length,
                                                      observe_syscall_site);

    g_in_mprotect_scan = false;

    if (found > 0) {
        LOGI("syscall hook: %s grants +X to [%p, %p): found %d syscall instruction(s) "
             "(not hooked)",
             origin, reinterpret_cast<void *>(target),
             reinterpret_cast<void *>(target + length), found);
    } else {
        LOGD("syscall hook: %s grants +X to [%p, %p): no syscall instruction found",
             origin, reinterpret_cast<void *>(target),
             reinterpret_cast<void *>(target + length));
    }
}

// syscall instrumentation 回调。
//
// 这里只处理 mprotect：其它 syscall 直接返回（保持低开销）。
// mprotect 的参数在 x0/x1/x2 里：addr / length / prot。
void on_syscall_instruction(void *address, DobbyRegisterContext *context) {
    if (context == nullptr) {
        return;
    }

    if (context->general.regs.x8 != static_cast<uint64_t>(__NR_mprotect)) {
        return;
    }

    char origin[64] = {};
    snprintf(origin, sizeof(origin), "mprotect@svc %p", address);

    scan_before_exec_grant(origin,
                           static_cast<uintptr_t>(context->general.regs.x0),
                           static_cast<size_t>(context->general.regs.x1),
                           static_cast<int>(context->general.regs.x2));
}

// libc mprotect 符号 hook：在真正授予 +X 之前扫描目标区间。
int hooked_mprotect(void *address, size_t length, int prot) {
    MprotectFunction original = g_original_mprotect;

    if (original == nullptr) {
        LOGE("syscall hook: mprotect trampoline is missing");
        return -1;
    }

    scan_before_exec_grant("mprotect@libc", reinterpret_cast<uintptr_t>(address),
                           length, prot);

    return original(address, length, prot);
}

// ---------------------------------------------------------------------------
// dlopen / android_dlopen_ext
// ---------------------------------------------------------------------------

void *hooked_dlopen(const char *filename, int flags) {
    DlopenFunction original = g_original_dlopen;

    if (original == nullptr) {
        LOGE("syscall hook: dlopen trampoline is missing");
        return nullptr;
    }

    void *handle = original(filename, flags);

    if (handle != nullptr && filename != nullptr) {
        box::syscall::scan_loaded_library(filename, hook_syscall_site);
    }

    return handle;
}

void *hooked_android_dlopen_ext(const char *filename, int flags, const void *extinfo) {
    AndroidDlopenExtFunction original = g_original_android_dlopen_ext;

    if (original == nullptr) {
        LOGE("syscall hook: android_dlopen_ext trampoline is missing");
        return nullptr;
    }

    void *handle = original(filename, flags, extinfo);

    if (handle != nullptr && filename != nullptr) {
        box::syscall::scan_loaded_library(filename, hook_syscall_site);
    }

    return handle;
}

// ---------------------------------------------------------------------------
// 安装
// ---------------------------------------------------------------------------

bool install_symbol_hook(const char *symbol,
                         dobby_dummy_func_t replacement,
                         dobby_dummy_func_t *original,
                         std::unordered_set<void *> &hooked_targets) {
    if (symbol == nullptr || replacement == nullptr || original == nullptr) {
        return false;
    }

    void *target = dlsym(RTLD_DEFAULT, symbol);

    if (target == nullptr) {
        LOGW("syscall hook: unable to find loader symbol %s: %s", symbol, dlerror());
        return false;
    }

    // dlopen 与 android_dlopen_ext 在部分实现里可能是同一个入口。
    if (!hooked_targets.emplace(target).second) {
        LOGW("syscall hook: skip %s: entry %p already hooked", symbol, target);
        return false;
    }

    // 复用通用安装器：补丁空间检查、trampoline 校验与日志都在 hook/ 层。
    if (!box::hook::install_hook_raw(target, replacement, original, symbol)) {
        hooked_targets.erase(target);
        LOGW("syscall hook: unable to hook loader symbol %s at %p", symbol, target);
        return false;
    }

    LOGI("syscall hook: installed loader hook for %s at %p", symbol, target);

    return true;
}

}  // namespace

int install_raw_syscall_hook() {
    std::lock_guard<std::mutex> lock(g_install_mutex);

    if (g_loader_hooks_installed) {
        LOGI("syscall hook: loader hooks already installed (%d)", g_loader_hooks_count);
        return g_loader_hooks_count;
    }

    std::unordered_set<void *> hooked_targets;
    int installed = 0;

    dobby_dummy_func_t original_dlopen = nullptr;

    if (install_symbol_hook("dlopen",
                            reinterpret_cast<dobby_dummy_func_t>(hooked_dlopen),
                            &original_dlopen,
                            hooked_targets)) {
        g_original_dlopen = reinterpret_cast<DlopenFunction>(original_dlopen);
        ++installed;
    }

    dobby_dummy_func_t original_android_dlopen_ext = nullptr;

    if (install_symbol_hook("android_dlopen_ext",
                            reinterpret_cast<dobby_dummy_func_t>(hooked_android_dlopen_ext),
                            &original_android_dlopen_ext,
                            hooked_targets)) {
        g_original_android_dlopen_ext =
            reinterpret_cast<AndroidDlopenExtFunction>(original_android_dlopen_ext);
        ++installed;
    }

    // mprotect 符号 hook 放在最后安装：安装它之前 Dobby 自己改页属性时不应该被我们拦到。
    dobby_dummy_func_t original_mprotect = nullptr;

    if (install_symbol_hook("mprotect",
                            reinterpret_cast<dobby_dummy_func_t>(hooked_mprotect),
                            &original_mprotect,
                            hooked_targets)) {
        g_original_mprotect = reinterpret_cast<MprotectFunction>(original_mprotect);
        ++installed;
    }

    g_loader_hooks_count = installed;
    g_loader_hooks_installed = installed > 0;

    LOGI("syscall hook: installed %d symbol hook(s)", installed);

    return installed;
}

namespace box::syscall {

void preload_init() {
    // 先读全局标志：后续加载监听和 mprotect 逻辑都要用。
    load_all_executive_mem_syscall_hook_from_env();

    // 1. 监听后续 so 加载。
    install_raw_syscall_hook();

    // 3. Virtual Android Application：preload 阶段理论上还拿不到应用之后才 dlopen 的 so，
    //    因此这里只记录当前已经映射的应用 so，不做扫描。
    if (is_android_java_process()) {
        LOGI("syscall hook: current process is a Virtual Android Application; "
             "application SO scanning is recorded but not implemented");
        record_virtual_application_libraries();
        return;
    }

    // 2. 直接启动的 ELF：扫描它自己的 executable PT_LOAD 并 hook。
    LOGI("syscall hook: current process is a directly started ELF; scanning main executable");

    const int found = scan_main_executable(hook_syscall_site);

    LOGI("syscall hook: main executable scan finished: %d syscall instruction(s)", found);
}

}  // namespace box::syscall
