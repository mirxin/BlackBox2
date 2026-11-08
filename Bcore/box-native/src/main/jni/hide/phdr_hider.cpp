#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "phdr_hider.h"

#include <dlfcn.h>
#include <limits.h>
#include <link.h>
#include <stdio.h>
#include <string.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>

#include "hide/hide_policy.h"
#include "hook/hook_slot.h"
#include "hook/libc/libc_hook.h"
#include "hook/self_libraries.h"
#include "log.h"

namespace box::hide {
namespace {

using IterateFn = int (*)(int (*)(struct dl_phdr_info *, size_t, void *), void *);

box::hook::HookSlot<IterateFn> g_original;
std::atomic<bool> g_installed{false};

// 运行期由其它模块（link）追加的伪装判定，见 phdr_hider.h。
std::atomic<ExtraDisguiseMatcher> g_extra_matcher{nullptr};

// 本库所在目录（以 '/' 结尾，可能是空串）与本库加载基址。
std::string g_own_directory;
void *g_own_base = nullptr;

// 检测方自己的模块：整条记录直接跳过。
//
// 检测方会在自己的 constructor 里用 dl_iterate_phdr 按 basename 找到自己，然后
// 对 PF_X 段做一次 CRC 基线；如果它的模块被 syscall 模块插桩过，基线就会和之后
// 的重算值不一致。把这条记录藏掉，它的基线采样根本不会发生（采样数为 0 时
// 自检直接返回），同时它也不会把自己的 so 列进“非系统模块”。
//
// 只按这一个名字过滤：其它访客 so 仍然保留记录（否则 libc++_shared 这类库的
// unwind 表会从 dl_iterate_phdr 里消失，C++ 异常展开可能失败）。
bool is_probe_module(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return false;
    }
    const char *slash = strrchr(path, '/');
    const char *name = slash != nullptr ? slash + 1 : path;
    return strcmp(name, "libvat_native.so") == 0;
}

// 需要在外部枚举者眼里“改个名字”的模块。
bool needs_disguise(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return false;
    }
    if (!g_own_directory.empty() &&
        strncmp(path, g_own_directory.c_str(), g_own_directory.size()) == 0) {
        return true;
    }
    if (strstr(path, "/virtual/cache/") != nullptr ||
        strstr(path, "/virtual/system/") != nullptr ||
        strstr(path, "/files/.shim/") != nullptr) {
        return true;
    }
    // 宿主库有时按文件名被重新映射到别的目录（hide 的 replace_module_mappings），
    // 这里再按 basename 兜底一次。名单与 PLT 后端、syscall 扫描共用一份。
    const char *slash = strrchr(path, '/');
    const char *name = slash != nullptr ? slash + 1 : path;
    if (box::hook::is_self_library(name)) {
        return true;
    }

    // 运行期下发的名单（link 模块）。放在最后，避免每次枚举都对热路径多一次
    // 原子读：编译期名单已经覆盖了绝大多数调用。
    ExtraDisguiseMatcher extra = g_extra_matcher.load(std::memory_order_acquire);
    return extra != nullptr && extra(path);
}

// 伪装成系统目录下的同名库：检测方只看路径前缀（/apex、/system、/vendor...）。
// 只改名字、不动 dlpi_addr / dlpi_phdr，unwinder 仍然能拿到这条记录的映射信息。
const char *disguised_name(const char *path, char *buffer, size_t size) {
    const char *slash = strrchr(path, '/');
    const char *name = slash != nullptr ? slash + 1 : path;
    snprintf(buffer, size, "/apex/com.android.runtime/lib64/%s", name);
    return buffer;
}

// 回调函数是否属于本库（框架自己的枚举）。
//
// 不能用“调用者返回地址”判断：dl_iterate_phdr 可能被内联/尾调用，返回地址
// 不一定可信；而回调函数指针是稳定的，且框架自己的回调都在本库里。
bool callback_is_framework(const void *callback) {
    Dl_info info{};
    if (dladdr(callback, &info) == 0 || info.dli_fbase == nullptr) {
        // 解析不出来时宁可不过滤，避免把框架自己的扫描也藏掉。
        return true;
    }
    // 宿主自己的库（libvmpreload / libvmcore / libdobby / ...）都在同一个
    // nativeLibraryDir 里，因此按目录前缀判断即可。检测方的 so 在自己的 APK
    // 目录或 /data/data/<pkg>/... 下，不会命中这个前缀。
    if (!g_own_directory.empty() && info.dli_fname != nullptr &&
        strncmp(info.dli_fname, g_own_directory.c_str(), g_own_directory.size()) == 0) {
        return true;
    }
    return info.dli_fbase == g_own_base;
}

// 解一条 ARM64 无条件直接跳转 b <imm26>，返回目标地址；不是 b 则返回 nullptr。
// bionic 的 libc 里 dl_iterate_phdr 往往就是一条跳到 linker 的 b。
void *decode_branch_target(void *function) {
    if (function == nullptr) {
        return nullptr;
    }
    const uint32_t word = *reinterpret_cast<const uint32_t *>(function);
    if ((word & 0xFC000000u) != 0x14000000u) {
        return nullptr;
    }
    const int32_t imm = static_cast<int32_t>(word << 6) >> 6;  // 符号扩展 imm26
    return static_cast<uint8_t *>(function) + static_cast<ptrdiff_t>(imm) * 4;
}

struct Bridge {
    int (*callback)(struct dl_phdr_info *, size_t, void *);
    void *data;
};

int filtered_callback(struct dl_phdr_info *info, size_t size, void *data) {
    auto *bridge = static_cast<Bridge *>(data);
    if (info == nullptr) {
        return bridge->callback(info, size, bridge->data);
    }
    // 整条记录删除是最激进的一招：任何枚举模块的工具都会“缺一块”，而不是看到
    // 一个换了名字的模块。默认关闭，只在显式打开 kHideProbeModule 时生效。
    if (hide_feature_enabled(kHideProbeModule) && is_probe_module(info->dlpi_name)) {
        return 0;
    }
    if (!hide_feature_enabled(kHideModuleDisguise)) {
        return bridge->callback(info, size, bridge->data);
    }
    if (!needs_disguise(info->dlpi_name)) {
        return bridge->callback(info, size, bridge->data);
    }

    // 复制一份 info 再换名字：调用方看到的 name 是系统路径，其余字段原样透传。
    struct dl_phdr_info copy;
    memset(&copy, 0, sizeof(copy));
    const size_t copy_size = size < sizeof(copy) ? size : sizeof(copy);
    memcpy(&copy, info, copy_size);
    char name[PATH_MAX];
    copy.dlpi_name = disguised_name(info->dlpi_name, name, sizeof(name));
    // size 必须跟着复制后的实际有效长度收窄：调用方的 size 可能来自更新的平台
    // 头文件（比本库编译时的 struct dl_phdr_info 更大），原样透传会让回调按
    // 更大结构去读栈上这份 copy，读到越界数据。
    return bridge->callback(&copy, copy_size, bridge->data);
}

int hooked_iterate(int (*callback)(struct dl_phdr_info *, size_t, void *), void *data) {
    const IterateFn original = g_original.get();
    if (original == nullptr) {
        return 0;
    }
    if (callback == nullptr) {
        return original(callback, data);
    }
    if (callback_is_framework(reinterpret_cast<const void *>(callback))) {
        return original(callback, data);
    }

    Bridge bridge{callback, data};
    return original(filtered_callback, &bridge);
}

}  // namespace

int install_phdr_hider(const char *own_directory) {
    if (g_installed.load(std::memory_order_acquire)) {
        return 0;
    }

    if (own_directory != nullptr && own_directory[0] == '/') {
        g_own_directory = own_directory;
    }

    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&install_phdr_hider), &info) != 0) {
        g_own_base = info.dli_fbase;
    }

    bool hooked = false;

    // 首选 libc 导出的 dl_iterate_phdr。bionic 里它常常只是
    //   b __loader_dl_iterate_phdr
    // 一条 4 字节跳转，装不下 Dobby 的 12/16 字节补丁，安装器会主动跳过。
    //
    // 只在配了 inline 腿时走这条，并且用 force_inline 明确「不要落到 PLT 腿」：
    // 如果让 PLT 腿接手，这次安装只会登记一个长期任务并返回「已安装」，把下面的
    // 保底路径挡掉，而 dl_iterate_phdr 的过滤必须进程级生效（宿主进程、系统库、
    // dlsym 指针都要拦住）。跳过它直接打 __loader_ 才是纯 PLT 配置下正确的做法
    // —— libc 的那条 4 字节 b 仍然落到这里。
    if (box::hook::uses_inline_hook()) {
        box::hook::libc::Installer installer;
        if (installer.valid()) {
            hooked = installer.hook("dl_iterate_phdr", &hooked_iterate, g_original,
                                    /*force_inline=*/true);
        }
    }

    // 退路：直接 hook linker 的真实实现 __loader_dl_iterate_phdr。libc 的那条
    // 4 字节 b 仍然会落到这里，所以对外行为一致。
    if (!hooked) {
        void *target = dlsym(RTLD_DEFAULT, "__loader_dl_iterate_phdr");
        if (target == nullptr) {
            void *handle = dlopen("ld-android.so", RTLD_NOW | RTLD_LOCAL);
            if (handle != nullptr) {
                target = dlsym(handle, "__loader_dl_iterate_phdr");
            }
        }
        if (target == nullptr) {
            // 最坏情况：dlsym 拿不到 linker 符号，就直接从 libc 的
            // dl_iterate_phdr 入口解 b 的目标地址。
            void *libc_entry = dlsym(RTLD_DEFAULT, "dl_iterate_phdr");
            target = decode_branch_target(libc_entry);
            if (target == libc_entry) {
                target = nullptr;
            }
        }
        if (target != nullptr) {
            // 这个符号在 linker 里（ld-android.so），不是 libc 导出的，PLT 腿要按
            // linker 限定 GOT 槽，否则一个都匹配不上。
            //
            // force_inline：dl_iterate_phdr 的过滤必须进程级生效 —— 检测方可能
            // 是我们的宿主进程、也可能是还没被 PLT 覆盖的 ELF，甚至是通过
            // dlsym 拿到指针后调用的。只改访客 so 的 GOT 槽会漏掉这些路径，
            // 所以在纯 PLT 后端下也允许对这一个符号下 inline 补丁。
            hooked = box::hook::install_hook_slot(target, &hooked_iterate, g_original,
                                                  "__loader_dl_iterate_phdr",
                                                  "ld-android.so",
                                                  /*force_inline=*/true);
        }
    }

    if (!hooked) {
        LOGW("hide: hook dl_iterate_phdr failed; module list stays visible");
        return 0;
    }

    g_installed.store(true, std::memory_order_release);
    LOGI("hide: dl_iterate_phdr hider installed (own dir=%s)",
         g_own_directory.empty() ? "<unknown>" : g_own_directory.c_str());
    return 1;
}

bool phdr_hider_installed() {
    return g_installed.load(std::memory_order_acquire);
}

void set_extra_disguise_matcher(ExtraDisguiseMatcher matcher) {
    g_extra_matcher.store(matcher, std::memory_order_release);
}

}  // namespace box::hide
