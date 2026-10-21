#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall_scan.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include <link.h>
#include <limits.h>
#include <strings.h>
#include <unistd.h>

#include "../log.h"
#include "BinarySyscallFinder.h"

// BinarySyscallFinder.h 里把 search_memory_syscall 的声明注释掉了（只保留了
// findSyscalls），但 .cpp 仍然导出了它。这里直接声明，避免修改该文件的接口。
extern "C" bool search_memory_syscall(
        uintptr_t start,
        uintptr_t end,
        const char *path,
        bool (*callback)(const char *, int, void *));

namespace box::syscall {

std::atomic<bool> all_executive_mem_syscall_hook{false};

namespace {

// ---------------------------------------------------------------------------
// maps 解析
// ---------------------------------------------------------------------------

struct MapsEntry {
    uintptr_t start = 0;
    uintptr_t end = 0;
    uint64_t offset = 0;
    char perm[8] = {};
    char path[PATH_MAX] = {};
};

// 逐行遍历 /proc/self/maps。fn 返回 false 时提前结束遍历。
// 返回 false 仅表示 maps 打不开。
template <typename Fn>
bool for_each_maps_entry(Fn &&fn) {
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        LOGE("syscall scan: unable to open /proc/self/maps");
        return false;
    }

    char line[PATH_MAX + 128];

    while (fgets(line, sizeof(line), maps) != nullptr) {
        unsigned long start = 0;
        unsigned long end = 0;
        unsigned long offset = 0;
        unsigned long inode = 0;
        char perm[8] = {};
        char dev[16] = {};
        int path_offset = 0;

        const int fields = sscanf(line, "%lx-%lx %7s %lx %15s %lu %n",
                                  &start, &end, perm, &offset, dev, &inode,
                                  &path_offset);

        if (fields < 6 || end <= start) {
            continue;
        }

        MapsEntry entry;
        entry.start = static_cast<uintptr_t>(start);
        entry.end = static_cast<uintptr_t>(end);
        entry.offset = static_cast<uint64_t>(offset);
        memcpy(entry.perm, perm, sizeof(entry.perm));

        const char *path = (path_offset > 0 && static_cast<size_t>(path_offset) < sizeof(line))
                               ? line + path_offset
                               : "";

        while (*path == ' ' || *path == '\t') {
            ++path;
        }

        size_t path_length = strcspn(path, "\r\n");
        if (path_length >= sizeof(entry.path)) {
            path_length = sizeof(entry.path) - 1;
        }
        memcpy(entry.path, path, path_length);
        entry.path[path_length] = '\0';

        if (!fn(entry)) {
            break;
        }
    }

    fclose(maps);
    return true;
}

const char *basename_of(const char *path) {
    if (path == nullptr) {
        return nullptr;
    }
    const char *name = strrchr(path, '/');
    return name == nullptr ? path : name + 1;
}

bool ends_with(const char *value, const char *suffix) {
    if (value == nullptr || suffix == nullptr) {
        return false;
    }
    const size_t value_length = strlen(value);
    const size_t suffix_length = strlen(suffix);
    if (value_length < suffix_length) {
        return false;
    }
    return strcmp(value + value_length - suffix_length, suffix) == 0;
}

// 本框架注入的 native 库：它们是我们的执行体，不属于应用 so。
bool is_injected_library_name(const char *name) {
    static const char *const kInjectedNames[] = {
        "libvmcore.so",
        "libvmpreload.so",
        "libdobby.so",
        "liblsplant.so",
        "liblzma.so",
    };

    if (name == nullptr) {
        return false;
    }

    for (const char *injected : kInjectedNames) {
        if (strcmp(name, injected) == 0) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------
// visitor 计数（findSyscalls / search_memory_syscall 的回调没有 userdata，
// 只能用 thread_local 上下文把计数和真正的 visitor 传进去）
// ---------------------------------------------------------------------------

struct ScanContext {
    SyscallSiteVisitor visitor = nullptr;
    int count = 0;
};

thread_local ScanContext *g_scan_context = nullptr;

bool scan_trampoline(const char *source, int syscall_number, void *site) {
    ScanContext *context = g_scan_context;
    if (context == nullptr) {
        return true;
    }

    ++context->count;

    return context->visitor != nullptr
               ? context->visitor(source, syscall_number, site)
               : true;
}

class ScanScope {
public:
    explicit ScanScope(ScanContext *context) : previous_(g_scan_context) {
        g_scan_context = context;
    }

    ~ScanScope() {
        g_scan_context = previous_;
    }

    ScanScope(const ScanScope &) = delete;
    ScanScope &operator=(const ScanScope &) = delete;

private:
    ScanContext *previous_;
};

// ---------------------------------------------------------------------------
// 主 executable 定位
// ---------------------------------------------------------------------------

bool read_self_exe(char *out, size_t size) {
    if (out == nullptr || size == 0) {
        return false;
    }
    const ssize_t length = readlink("/proc/self/exe", out, size - 1);
    if (length <= 0) {
        out[0] = '\0';
        return false;
    }
    out[length] = '\0';
    return true;
}

// 找到包含 address、且 offset == 0 的 mapping 的路径。
// 对于 "linker64 PROGRAM" 这种启动方式，/proc/self/exe 是 linker64，
// 但 PROGRAM 会以 offset 0 映射，因此可以据此拿回真正的 main executable。
bool resolve_path_for_address(uintptr_t address, char *out, size_t size) {
    if (out == nullptr || size == 0) {
        return false;
    }

    std::string found;

    for_each_maps_entry([&](const MapsEntry &entry) {
        if (address < entry.start || address >= entry.end) {
            return true;
        }
        if (entry.offset != 0 || entry.path[0] == '\0') {
            return true;
        }
        found = entry.path;
        return false;
    });

    if (found.empty()) {
        return false;
    }

    snprintf(out, size, "%s", found.c_str());
    return true;
}

struct MainExecScanContext {
    SyscallSiteVisitor visitor = nullptr;
    int count = 0;
};

int scan_main_executable_phdr(struct dl_phdr_info *info, size_t, void *data) {
    auto *context = static_cast<MainExecScanContext *>(data);
    if (info == nullptr || context == nullptr) {
        return 1;
    }

    // 主程序在 dl_iterate_phdr 里是第一个条目，且 dlpi_name 为空。
    if (info->dlpi_name != nullptr && info->dlpi_name[0] != '\0') {
        return 0;  // 不是主程序，继续找
    }

    char executable[PATH_MAX] = {};
    if (!resolve_path_for_address(info->dlpi_addr, executable, sizeof(executable))) {
        read_self_exe(executable, sizeof(executable));
    }

    // 系统进程（例如 app_process）的 main executable 是 /system/bin/...
    // 不是“直接启动的应用 ELF”，不扫描。
    if (executable[0] != '\0' && is_system_library_path(executable)) {
        LOGI("syscall scan: skip system main executable %s", executable);
        return 1;
    }

    const char *source = executable[0] != '\0' ? executable : "main-executable";

    for (int index = 0; index < info->dlpi_phnum; ++index) {
        const ElfW(Phdr) &phdr = info->dlpi_phdr[index];

        if (phdr.p_type != PT_LOAD) {
            continue;
        }
        if ((phdr.p_flags & PF_X) == 0 || phdr.p_memsz == 0) {
            continue;
        }

        const uintptr_t start = info->dlpi_addr + phdr.p_vaddr;
        const uintptr_t end = start + phdr.p_memsz;

        context->count += scan_memory_range(source, start, end, context->visitor);
    }

    return 1;
}

// 同一个文件只扫描一次。
std::mutex g_scanned_file_mutex;
std::set<std::string> g_scanned_files;

int scan_file_with_finder(const char *path, SyscallSiteVisitor visitor) {
    ScanContext context;
    context.visitor = visitor;

    ScanScope scope(&context);
    findSyscalls(path, scan_trampoline);

    return context.count;
}

}  // namespace

// ---------------------------------------------------------------------------
// 标志
// ---------------------------------------------------------------------------

void set_all_executive_mem_syscall_hook(bool enabled) {
    all_executive_mem_syscall_hook.store(enabled, std::memory_order_release);
    LOGI("syscall scan: all_executive_mem_syscall_hook=%d", enabled ? 1 : 0);
}

bool is_all_executive_mem_syscall_hook_enabled() {
    return all_executive_mem_syscall_hook.load(std::memory_order_acquire);
}

void load_all_executive_mem_syscall_hook_from_env() {
    const char *value = getenv("BOX_VM_ALL_EXEC_MEM_SYSCALL_HOOK");
    if (value == nullptr || value[0] == '\0') {
        return;
    }

    const bool enabled = strcmp(value, "1") == 0 ||
                         strcasecmp(value, "true") == 0 ||
                         strcasecmp(value, "on") == 0 ||
                         strcasecmp(value, "yes") == 0;

    set_all_executive_mem_syscall_hook(enabled);
}

// ---------------------------------------------------------------------------
// 应用 so 判定
// ---------------------------------------------------------------------------

namespace {

// maps 里被 unlink 的映射会带 " (deleted)" 后缀，去掉后才好做路径匹配。
std::string strip_deleted_suffix(const char *path) {
    if (path == nullptr) {
        return {};
    }

    static const char kDeletedSuffix[] = " (deleted)";
    const size_t deleted_length = sizeof(kDeletedSuffix) - 1;

    std::string value(path);

    if (value.size() > deleted_length &&
        value.compare(value.size() - deleted_length, deleted_length, kDeletedSuffix) == 0) {
        value.resize(value.size() - deleted_length);
    }

    return value;
}

}  // namespace

bool is_system_library_path(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return false;
    }

    static const char *const kSystemPrefixes[] = {
        "/apex/",
        "/system/",
        "/system_ext/",
        "/vendor/",
        "/product/",
        "/odm/",
        "/oem/",
        "/bionic/",
        "/data/asan/",
        "/data/nativetest/",
        "/data/nativetest64/",
        "/data/local/tmp/",
        "/sbin/",
        "/bin/",
        "/lib/",
        "/lib64/",
        "/usr/lib/",
        "/usr/lib64/",
    };

    for (const char *prefix : kSystemPrefixes) {
        if (strncmp(path, prefix, strlen(prefix)) == 0) {
            return true;
        }
    }

    return false;
}

bool is_app_so_path(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return false;  // 只有解析成绝对路径之后才能判断
    }

    const std::string normalized = strip_deleted_suffix(path);

    if (normalized.empty()) {
        return false;
    }
    if (!ends_with(normalized.c_str(), ".so")) {
        return false;
    }
    if (is_system_library_path(normalized.c_str())) {
        return false;
    }
    if (is_injected_library_name(basename_of(normalized.c_str()))) {
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 加载监听 / 区间扫描
// ---------------------------------------------------------------------------

int scan_loaded_library(const char *requested_path, SyscallSiteVisitor visitor) {
    if (requested_path == nullptr || requested_path[0] == '\0' || visitor == nullptr) {
        return 0;
    }

    const char *requested_name = basename_of(requested_path);
    if (requested_name == nullptr || requested_name[0] == '\0') {
        return 0;
    }

    // dlopen 的入参可能是相对路径 / 软链接，真实映射路径以 maps 为准。
    std::vector<std::string> candidates;

    for_each_maps_entry([&](const MapsEntry &entry) {
        if (entry.path[0] == '\0' || !is_app_so_path(entry.path)) {
            return true;
        }

        const std::string mapped_path = strip_deleted_suffix(entry.path);
        const char *mapped_name = basename_of(mapped_path.c_str());
        if (mapped_name == nullptr || strcmp(mapped_name, requested_name) != 0) {
            return true;
        }

        if (std::find(candidates.begin(), candidates.end(), mapped_path) == candidates.end()) {
            candidates.push_back(mapped_path);
        }

        return true;
    });

    if (candidates.empty() && requested_path[0] == '/' && is_app_so_path(requested_path)) {
        candidates.emplace_back(requested_path);
    }

    int scanned = 0;

    for (const std::string &path : candidates) {
        {
            std::lock_guard<std::mutex> lock(g_scanned_file_mutex);
            if (!g_scanned_files.insert(path).second) {
                LOGD("syscall scan: application SO already scanned: %s", path.c_str());
                continue;
            }
        }

        LOGI("syscall scan: scanning loaded application SO %s", path.c_str());

        const int found = scan_file_with_finder(path.c_str(), visitor);

        ++scanned;
        LOGI("syscall scan: %s has %d syscall instruction(s)", path.c_str(), found);
    }

    return scanned;
}

int scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                      SyscallSiteVisitor visitor) {
    if (start >= end || visitor == nullptr) {
        return 0;
    }

    ScanContext context;
    context.visitor = visitor;

    ScanScope scope(&context);
    search_memory_syscall(start, end, source != nullptr ? source : "", scan_trampoline);

    return context.count;
}

int scan_main_executable(SyscallSiteVisitor visitor) {
    if (visitor == nullptr) {
        return 0;
    }

    MainExecScanContext context;
    context.visitor = visitor;

    dl_iterate_phdr(scan_main_executable_phdr, &context);

    return context.count;
}

// ---------------------------------------------------------------------------
// 进程类型判定 / Virtual Android Application 记录
// ---------------------------------------------------------------------------

bool is_android_java_process() {
    bool found = false;

    for_each_maps_entry([&](const MapsEntry &entry) {
        if (entry.path[0] == '\0') {
            return true;
        }

        if (strstr(entry.path, "/libart.so") != nullptr ||
            strstr(entry.path, "/libandroid_runtime.so") != nullptr) {
            found = true;
            return false;
        }

        return true;
    });

    return found;
}

void record_virtual_application_libraries() {
    std::set<std::string> libraries;

    for_each_maps_entry([&](const MapsEntry &entry) {
        if (entry.path[0] != '\0' && is_app_so_path(entry.path)) {
            libraries.insert(strip_deleted_suffix(entry.path));
        }
        return true;
    });

    LOGI("syscall scan: virtual android application has %zu loaded application SO(s) recorded; "
         "scanning them at preload is not implemented",
         libraries.size());

    for (const std::string &path : libraries) {
        LOGI("syscall scan: recorded application SO %s", path.c_str());
    }
}

// ---------------------------------------------------------------------------
// mprotect 目标区间状态
// ---------------------------------------------------------------------------

bool query_memory_range(uintptr_t address, size_t length, MemoryRangeState *state) {
    if (state == nullptr || length == 0 || address == 0) {
        return false;
    }

    const uintptr_t end = address + length;
    if (end <= address) {
        return false;  // 溢出
    }

    uintptr_t cursor = address;
    bool all_executable = true;
    bool all_readable = true;

    const bool completed = for_each_maps_entry([&](const MapsEntry &entry) {
        if (entry.end <= cursor) {
            return true;
        }
        if (entry.start > cursor) {
            return false;  // 中间有空洞，mprotect 会失败，不继续
        }

        if (strchr(entry.perm, 'x') == nullptr) {
            all_executable = false;
        }
        if (strchr(entry.perm, 'r') == nullptr) {
            all_readable = false;
        }

        cursor = entry.end < end ? entry.end : end;
        return cursor < end;
    });

    if (!completed) {
        return false;
    }

    *state = MemoryRangeState{};
    state->fully_mapped = cursor >= end;
    state->all_executable = state->fully_mapped && all_executable;
    state->all_readable = state->fully_mapped && all_readable;

    return true;
}

}  // namespace box::syscall

extern "C" void box_vm_set_all_executive_mem_syscall_hook(bool enabled) {
    box::syscall::set_all_executive_mem_syscall_hook(enabled);
}

extern "C" int box_vm_is_all_executive_mem_syscall_hook_enabled(void) {
    return box::syscall::is_all_executive_mem_syscall_hook_enabled() ? 1 : 0;
}
