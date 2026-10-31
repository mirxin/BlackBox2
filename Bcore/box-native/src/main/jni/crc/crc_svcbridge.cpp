#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_svcbridge.h"

#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <asm/unistd.h>

#include <atomic>
#include <cstddef>

#include "crc_filehook.h"
#include "crc_image.h"
#include "crc_snapshot.h"
#include "log.h"
#include "syscall/syscall_hook.h"

#ifndef __NR_openat2
#define __NR_openat2 437
#endif
#ifndef AT_EMPTY_PATH
#define AT_EMPTY_PATH 0x1000
#endif
#ifndef __NR_statx
#define __NR_statx 291
#endif
#ifndef __NR_pkey_mprotect
#define __NR_pkey_mprotect 288
#endif

// 匿名跳板的汇编入口（定义见本文件末尾）。
extern "C" long crc_syscall_gate();

namespace box::crc {
namespace {

// 检测方跳板的固定机器码（见 crc_svcbridge.h 顶部注释）。
constexpr uint32_t kStubWord0 = 0xAA0603E8u;  // orr x8, xzr, x6
constexpr uint32_t kStubWord1 = 0xD4000001u;  // svc #0
constexpr uint32_t kStubWord2 = 0xD65F03C0u;  // ret

// 替换后的跳板：ldr x16, #8 ; br x16 ; <64 位 gate 地址>
constexpr uint32_t kTrampolineLdr = 0x58000050u;
constexpr uint32_t kTrampolineBr = 0xD61F0200u;

// openat2 的 struct open_how（内核 UAPI 布局）。
struct OpenHow {
    uint64_t flags;
    uint64_t mode;
    uint64_t resolve;
};

std::atomic<bool> g_installed{false};

long raw_syscall6(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    register long x4 __asm__("x4") = a4;
    register long x5 __asm__("x5") = a5;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory", "cc");
    return x0;
}

// 用 mincore 判断页是否已映射，避免对野地址直接取值触发 SIGSEGV。
bool page_is_mapped(uintptr_t address) {
    unsigned char resident = 0;
    const long result =
        raw_syscall6(__NR_mincore, static_cast<long>(address), 4096,
                     reinterpret_cast<long>(&resident), 0, 0, 0);
    return result == 0 && (resident & 1u) != 0;
}

// 用 /proc/self/fd 反查 fd 当前指向什么，再确认是不是我们生成的镜像。
//
// 不能只靠“记住打开过的 fd 号”：检测方可以用自己的内联 svc 打开、关闭，
// fd 号会被复用，缓存一条旧记录就可能把无关文件 stat 成 libc。
size_t resolve_fd_module(int fd) {
    if (fd < 0) {
        return SIZE_MAX;
    }
    char link[64];
    const int written = snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(link)) {
        return SIZE_MAX;
    }
    char target[PATH_MAX];
    const long count = raw_syscall6(__NR_readlinkat, AT_FDCWD,
                                    reinterpret_cast<long>(link),
                                    reinterpret_cast<long>(target),
                                    static_cast<long>(sizeof(target) - 1), 0, 0);
    if (count <= 0) {
        return SIZE_MAX;
    }
    target[count] = '\0';
    return module_index_for_image_path(target);
}

// 把检测方的匿名跳板改接到本模块的 gate。
void patch_stub_page(uintptr_t address, size_t length) {
    if (address == 0 || (address & 0xFFFu) != 0 || length < 16) {
        return;
    }
    if (!page_is_mapped(address)) {
        return;
    }

    const auto *words = reinterpret_cast<const uint32_t *>(address);
    if (words[0] != kStubWord0 || words[1] != kStubWord1 || words[2] != kStubWord2) {
        return;
    }

    // 跳板页刚由 mmap(PROT_READ|PROT_WRITE) 建出来，此刻仍是可写的；如果在
    // 这里已经是 r-x，说明它不是“刚创建”的跳板，直接放弃，避免写只读页崩溃。
    const long writable = raw_syscall6(__NR_mprotect, static_cast<long>(address), 4096,
                                       PROT_READ | PROT_WRITE, 0, 0, 0);
    if (writable != 0) {
        return;
    }

    const uint64_t gate = reinterpret_cast<uint64_t>(&crc_syscall_gate);
    uint32_t patch[4];
    patch[0] = kTrampolineLdr;
    patch[1] = kTrampolineBr;
    patch[2] = static_cast<uint32_t>(gate & 0xFFFFFFFFu);
    patch[3] = static_cast<uint32_t>((gate >> 32) & 0xFFFFFFFFu);

    memcpy(reinterpret_cast<void *>(address), patch, sizeof(patch));
    __builtin___clear_cache(reinterpret_cast<char *>(address),
                            reinterpret_cast<char *>(address) + sizeof(patch));
    LOGI("crc: anonymous syscall stub at %p redirected to gate",
         reinterpret_cast<void *>(address));
}

// mprotect 的 pre-svc 观察者。只有“变成可执行”的调用才需要看。
void on_svc_mprotect(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) != static_cast<int>(__NR_mprotect)) {
        return;
    }

    const int prot = static_cast<int>(context->general.regs.x2);
    if ((prot & PROT_EXEC) == 0 || (prot & PROT_WRITE) != 0) {
        return;
    }

    patch_stub_page(static_cast<uintptr_t>(context->general.regs.x0),
                    static_cast<size_t>(context->general.regs.x1));
}

const char *redirect_path(int dirfd, const char *path, int flags, size_t *module_out) {
    const size_t module = find_redirect_module(dirfd, path, flags);
    if (module == SIZE_MAX) {
        return nullptr;
    }
    const char *image = refresh_image_file(module);
    if (image == nullptr) {
        return nullptr;
    }
    if (module_out != nullptr) {
        *module_out = module;
    }
    return image;
}

// 直连 svc 的 openat2：目标模块的只读打开换成镜像文件。
void on_svc_openat2(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) != static_cast<int>(__NR_openat2)) {
        return;
    }

    const int dirfd = static_cast<int>(context->general.regs.x0);
    const auto *path = reinterpret_cast<const char *>(context->general.regs.x1);
    const auto *how = reinterpret_cast<const OpenHow *>(context->general.regs.x2);
    if (path == nullptr || how == nullptr) {
        return;
    }

    const char *image = redirect_path(dirfd, path, static_cast<int>(how->flags), nullptr);
    if (image == nullptr) {
        return;
    }
    context->general.regs.x1 = reinterpret_cast<uint64_t>(image);
}

// 直连 svc 的 openat：与 openat2 同一处理（兼容老内核里没有 openat2 的路径）。
void on_svc_openat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) != static_cast<int>(__NR_openat)) {
        return;
    }

    const int dirfd = static_cast<int>(context->general.regs.x0);
    const auto *path = reinterpret_cast<const char *>(context->general.regs.x1);
    if (path == nullptr) {
        return;
    }

    const char *image =
        redirect_path(dirfd, path, static_cast<int>(context->general.regs.x2), nullptr);
    if (image == nullptr) {
        return;
    }
    context->general.regs.x1 = reinterpret_cast<uint64_t>(image);
}

// newfstatat(fd, "", &st, AT_EMPTY_PATH)：把空路径换成真实模块路径，让
// st_dev/st_ino/st_size 与 /proc/self/maps 里的映射对得上。这是检测方用来
// 判断“读到的磁盘文件是不是活内存镜像”的关键一步。
void on_svc_newfstatat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) != static_cast<int>(__NR_newfstatat)) {
        return;
    }

    if ((static_cast<int>(context->general.regs.x3) & AT_EMPTY_PATH) == 0) {
        return;
    }
    // newfstatat 允许 path 传 NULL（等价于空串），两种都算 AT_EMPTY_PATH。
    const auto *path = reinterpret_cast<const char *>(context->general.regs.x1);
    if (path != nullptr && path[0] != '\0') {
        return;
    }

    const size_t module = resolve_fd_module(static_cast<int>(context->general.regs.x0));
    if (module == SIZE_MAX) {
        return;
    }
    const ImageModule *image = image_module_at(module);
    if (image == nullptr) {
        return;
    }

    context->general.regs.x1 = reinterpret_cast<uint64_t>(image->path);
    context->general.regs.x3 = 0;
}

// fstat(fd, &st)：同样改写成对真实模块路径的 newfstatat。
void on_svc_fstat(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) != static_cast<int>(__NR_fstat)) {
        return;
    }

    const size_t module = resolve_fd_module(static_cast<int>(context->general.regs.x0));
    if (module == SIZE_MAX) {
        return;
    }
    const ImageModule *image = image_module_at(module);
    if (image == nullptr) {
        return;
    }

    const uint64_t stat_buffer = context->general.regs.x1;
    context->general.regs.x8 = static_cast<uint64_t>(__NR_newfstatat);
    context->general.regs.x0 = static_cast<uint64_t>(AT_FDCWD);
    context->general.regs.x1 = reinterpret_cast<uint64_t>(image->path);
    context->general.regs.x2 = stat_buffer;
    context->general.regs.x3 = 0;
}

// statx(dirfd, path, flags, mask, struct statx*)：检测方检查 fd 身份的另一条常用
// 入口（比 newfstatat 新，还能拿到 stx_mnt_id/btime）。AT_EMPTY_PATH 同样有效，
// 命中目标模块的 fd 时把 path 换成真实模块路径并把 flags 清零。
//
// 寄存器位置：x0 dirfd、x1 path、x2 flags、x3 mask、x4 statx 缓冲。
void on_svc_statx(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) != static_cast<int>(__NR_statx)) {
        return;
    }

    if ((static_cast<int>(context->general.regs.x2) & AT_EMPTY_PATH) == 0) {
        return;
    }
    const auto *path = reinterpret_cast<const char *>(context->general.regs.x1);
    if (path != nullptr && path[0] != '\0') {
        return;
    }

    const size_t module = resolve_fd_module(static_cast<int>(context->general.regs.x0));
    if (module == SIZE_MAX) {
        return;
    }
    const ImageModule *image = image_module_at(module);
    if (image == nullptr) {
        return;
    }

    // x2 是 flags（清掉，因为路径换成了绝对路径），x3（mask）原样保留。
    context->general.regs.x0 = static_cast<uint64_t>(AT_FDCWD);
    context->general.regs.x1 = reinterpret_cast<uint64_t>(image->path);
    context->general.regs.x2 = 0;
}

// pkey_mprotect 与 mprotect 只差第 4 个参数（pkey），跳板检测同源。
void on_svc_pkey_mprotect(void *site, DobbyRegisterContext *context) {
    (void)site;
    if (context == nullptr) {
        return;
    }
    if (static_cast<int>(context->general.regs.x8) !=
        static_cast<int>(__NR_pkey_mprotect)) {
        return;
    }

    const int prot = static_cast<int>(context->general.regs.x2);
    if ((prot & PROT_EXEC) == 0 || (prot & PROT_WRITE) != 0) {
        return;
    }

    patch_stub_page(static_cast<uintptr_t>(context->general.regs.x0),
                    static_cast<size_t>(context->general.regs.x1));
}

}  // namespace

// gate 的汇编入口：保持 x0..x5 原样，把 x6（syscall 号）作为第 7 个参数
// 压到栈上，再调用 C 实现。
extern "C" long crc_syscall_gate_impl(long, long, long, long, long, long, long);

// 用顶层 asm 定义入口，而不是 __attribute__((naked))：AArch64 的 naked 只有
// 较新的 clang 才支持，顶层 asm 在任何 NDK 版本上都能编。
//
// 入口约定：x0..x5 保持原样，x6 是检测方跳板传入的 syscall 号；按 AAPCS 第 7
// 个参数走栈，所以这里把它压到 [sp] 再 bl。
//
// 为什么不用尾调用（b 而不是 bl+ret）：栈参数占了 [sp, #16)，而 impl 的 ret
// 直接回到跳板调用者，调用者期望 sp 与本跳板入口一致，尾调用会把这块参数区
// 留在栈上（16 字节泄漏，调用者在 sp 相对寻址时会读到错位数据）。bl + 显式
// 恢复 sp 才是既传参又不破坏调用者栈帧的形式。
__asm__(
    ".text\n"
    ".balign 4\n"
    ".global crc_syscall_gate\n"
    ".type crc_syscall_gate, %function\n"
    "crc_syscall_gate:\n"
    "stp x29, x30, [sp, #-16]!\n"
    "mov x29, sp\n"
    "sub sp, sp, #16\n"
    "str x6, [sp]\n"
    "bl crc_syscall_gate_impl\n"
    "add sp, sp, #16\n"
    "ldp x29, x30, [sp], #16\n"
    "ret\n"
    ".size crc_syscall_gate, . - crc_syscall_gate\n");

extern "C" long crc_syscall_gate_impl(long a0, long a1, long a2, long a3, long a4,
                                      long a5, long nr) {
    if (nr == __NR_openat2) {
        const auto *path = reinterpret_cast<const char *>(a1);
        const auto *how = reinterpret_cast<const OpenHow *>(a2);
        if (path != nullptr && how != nullptr) {
            const char *image =
                redirect_path(static_cast<int>(a0), path, static_cast<int>(how->flags), nullptr);
            if (image != nullptr) {
                return raw_syscall6(nr, a0, reinterpret_cast<long>(image), a2, a3, a4, a5);
            }
        }
    } else if (nr == __NR_openat) {
        const auto *path = reinterpret_cast<const char *>(a1);
        if (path != nullptr) {
            const char *image =
                redirect_path(static_cast<int>(a0), path, static_cast<int>(a2), nullptr);
            if (image != nullptr) {
                return raw_syscall6(nr, a0, reinterpret_cast<long>(image), a2, a3, a4, a5);
            }
        }
    } else if (nr == __NR_newfstatat) {
        const auto *path = reinterpret_cast<const char *>(a1);
        if ((static_cast<int>(a3) & AT_EMPTY_PATH) != 0 &&
            (path == nullptr || path[0] == '\0')) {
            const size_t module = resolve_fd_module(static_cast<int>(a0));
            if (module != SIZE_MAX) {
                const ImageModule *image = image_module_at(module);
                if (image != nullptr) {
                    return raw_syscall6(__NR_newfstatat, AT_FDCWD,
                                        reinterpret_cast<long>(image->path), a2, 0, 0, 0);
                }
            }
        }
    } else if (nr == __NR_fstat) {
        const size_t module = resolve_fd_module(static_cast<int>(a0));
        if (module != SIZE_MAX) {
            const ImageModule *image = image_module_at(module);
            if (image != nullptr) {
                return raw_syscall6(__NR_newfstatat, AT_FDCWD,
                                    reinterpret_cast<long>(image->path), a1, 0, 0, 0);
            }
        }
    } else if (nr == __NR_statx) {
        // statx(dirfd, path, flags, mask, statx*)：只改写 fd 身份查询这一种。
        const auto *path = reinterpret_cast<const char *>(a1);
        if ((static_cast<int>(a2) & AT_EMPTY_PATH) != 0 &&
            (path == nullptr || path[0] == '\0')) {
            const size_t module = resolve_fd_module(static_cast<int>(a0));
            if (module != SIZE_MAX) {
                const ImageModule *image = image_module_at(module);
                if (image != nullptr) {
                    return raw_syscall6(nr, AT_FDCWD,
                                        reinterpret_cast<long>(image->path), 0, a3, a4, a5);
                }
            }
        }
    }

    return raw_syscall6(nr, a0, a1, a2, a3, a4, a5);
}

bool install_svc_bridge() {
    if (g_installed.load(std::memory_order_acquire)) {
        return true;
    }

    const bool mprotect_ok =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_mprotect),
                                                 &on_svc_mprotect);
    const bool openat2_ok =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_openat2),
                                                 &on_svc_openat2);
    const bool openat_ok =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_openat),
                                                 &on_svc_openat);
    const bool newfstatat_ok =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_newfstatat),
                                                 &on_svc_newfstatat);
    const bool fstat_ok =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_fstat),
                                                 &on_svc_fstat);
    const bool statx_ok =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_statx),
                                                 &on_svc_statx);
    const bool pkey_ok =
        box::syscall_hook::register_svc_observer(static_cast<int>(__NR_pkey_mprotect),
                                                 &on_svc_pkey_mprotect);

    const bool any = mprotect_ok || openat2_ok || openat_ok || newfstatat_ok || fstat_ok ||
                     statx_ok || pkey_ok;
    if (!any) {
        LOGW("crc: register svc observers failed; raw svc bypass stays unprotected");
    }

    g_installed.store(true, std::memory_order_release);
    LOGI("crc: svc bridge %s (mprotect=%s openat2=%s openat=%s newfstatat=%s "
         "fstat=%s statx=%s pkey_mprotect=%s)",
         any ? "installed" : "unavailable",
         mprotect_ok ? "on" : "off", openat2_ok ? "on" : "off",
         openat_ok ? "on" : "off", newfstatat_ok ? "on" : "off",
         fstat_ok ? "on" : "off", statx_ok ? "on" : "off",
         pkey_ok ? "on" : "off");
    return any;
}

bool svc_bridge_installed() {
    return g_installed.load(std::memory_order_acquire);
}

}  // namespace box::crc
