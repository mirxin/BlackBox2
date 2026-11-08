#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_svcbridge.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <asm/unistd.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <dobby.h>

#include "crc_filehook.h"
#include "crc_image.h"
#include "crc_snapshot.h"
#include "io/view_filter.h"
#include "log.h"
#include "syscall/BinarySyscallFinder.h"
#include "syscall/hooks/hooks.h"
#include "syscall/syscall_hook.h"
#include "syscall/syscall_scan.h"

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
#ifndef __NR_getdents64
#define __NR_getdents64 61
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

// 取第 index 个模块的真实路径，供写进 syscall 参数寄存器用。
//
// 为什么必须拷一份：image_module_at() 返回的是活动表内部地址，而 add_image_module
// 会在运行期整体替换表。观察者改完寄存器就返回，内核是在**之后**才去读那块内存
// 的，中间完全可能插进一次发布——那时表里已经是新内容。线程局部缓冲在这条路径上
// 足够安全：观察者返回后紧接着就是这条 svc 自己执行，同一线程上不会有第二次调用
// 改写它。
const char *register_module_path(size_t module) {
    thread_local char path[PATH_MAX];
    if (!copy_image_module_path(module, path, sizeof(path))) {
        return nullptr;
    }
    return path;
}

// 把检测方的匿名跳板改接到本模块的 gate。
void patch_stub_page(uintptr_t address, size_t length) {
    if (address == 0 || (address & 0xFFFu) != 0 || length < 16) {
        return;
    }
    // 先做特征匹配再动页权限：调用方给的地址可能已经失效（maps 快照之后被
    // munmap），也可能不是跳板。用 read_self_memory（raw process_vm_readv）读，
    // 读不到就放弃，绝不直接解引用。
    uint32_t words[3] = {};
    if (box::syscall_hook::read_self_memory(address, words, sizeof(words)) != sizeof(words)) {
        return;
    }
    if (words[0] != kStubWord0 || words[1] != kStubWord1 || words[2] != kStubWord2) {
        return;
    }

    // 两条调用路径的页权限不同：
    //   - mprotect 观察者：检测方正在把页从 rw 改成 r-x，此刻仍可写；
    //   - 巡检线程：页已经是 r-x，需要先临时加写权限。
    // 两种都先无条件 mprotect 成 RW；对私有匿名映射一定成功，失败就说明这页
    // 不是我们的目标（例如 MAP_SHARED 只读文件映射），直接放弃。
    if (raw_syscall6(__NR_mprotect, static_cast<long>(address), 4096,
                     PROT_READ | PROT_WRITE, 0, 0, 0) != 0) {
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

    // 必须把执行权限还回去：跳板页马上就要被检测方当作代码调用，留在 RW 上
    // 会直接 SIGSEGV（检测方的检测流程就再也跑不完，拿不到它的自检结果）。
    if (raw_syscall6(__NR_mprotect, static_cast<long>(address), 4096,
                     PROT_READ | PROT_EXEC, 0, 0, 0) != 0) {
        LOGW("crc: unable to restore RX on syscall stub page at %p (errno=%d)",
             reinterpret_cast<void *>(address), errno);
    }
    LOGI("crc: anonymous syscall stub at %p redirected to gate",
         reinterpret_cast<void *>(address));
}

// ---------------------------------------------------------------------------
// 主动巡检：不依赖 syscall 模块的插桩时序
//
// 检测方对磁盘侧的两条读路径都必须被改掉，否则它读到的是**真实** libc.so：
//
//   1. readFileRawTrusted() 走 raw_stub_syscall6()：svc 在它自己 mmap 的匿名
//      可执行页里（跳板），只有“它把该页 mprotect 成 r-x 的那一刻”能观察到。
//      -> sweep_anonymous_stubs() 直接扫匿名可执行页做特征匹配，不依赖任何 hook。
//
//   2. readFileRaw() 用 raw_openat() / raw_newfstatat()：svc 是它 so 文本段里的
//      **静态指令**。框架的 syscall 模块本该扫到并插桩，但只要扫描链路没命中
//      （加载早于监听、站点在短函数里被 skip、so 在框架目录下……）就完全绕过。
//      -> instrument_probe_modules() 自己扫一遍应用 so 的可执行段，把 openat /
//         openat2 / newfstatat / fstat / statx 站点装上 crc 自己的处理函数。
//
// 注意内存侧无法隐藏：检测方用 crc32Of(region.start, ...) 直接读自己的地址空间，
// 没有任何 syscall 可以拦截。所以必须让磁盘侧返回与活内存一致的字节 —— 这正是
// crc 镜像文件的语义。
// ---------------------------------------------------------------------------

int sweep_anonymous_stubs() {
    int patched = 0;
    // 每轮最多检查这么多页：进程里匿名可执行映射可能很多（ART JIT、Dobby 的
    // 跳板池……），无上限地逐页 process_vm_readv 会明显拖慢后台线程。
    constexpr int kMaxPagesPerSweep = 4096;
    constexpr uintptr_t kPage = 4096;
    constexpr size_t kMaxSweepBytes = 256u * 1024u;
    // 批量读取窗口：一次 process_vm_readv 拷 16KB（4 页）比每页一次系统调用
    // 便宜一个数量级，而匿名可执行映射绝大多数就是 1~4 页。
    constexpr size_t kBatchPages = 4;
    constexpr size_t kBatchBytes = kPage * kBatchPages;
    uint8_t window[kBatchBytes];
    int inspected = 0;

    box::syscall_hook::for_each_maps_entry([&](const box::syscall_hook::MapsEntry &entry) {
        if (inspected >= kMaxPagesPerSweep) {
            return false;
        }
        // 有名字的文件映射不是检测方的匿名跳板。
        if (entry.path[0] == '/') {
            return true;
        }
        // 跳板在调用前一定是 r-x：没有 x 不是代码页，没有 r 读不了（execute-only）。
        if (strchr(entry.perm, 'x') == nullptr || strchr(entry.perm, 'r') == nullptr) {
            return true;
        }
        // 真正的跳板是“一页 mmap + 三条指令”。ART 的 JIT cache 可能几十 MB，
        // 按页扫会白白吃掉 CPU，这里只处理小映射（检测方用的是 4KB）。
        if (entry.end - entry.start > kMaxSweepBytes) {
            return true;
        }
        const uintptr_t first = (entry.start + kPage - 1) & ~(kPage - 1);
        for (uintptr_t address = first; address < entry.end;) {
            if (inspected >= kMaxPagesPerSweep) {
                return false;
            }
            // 一次读满一个窗口，窗口内逐页做特征匹配。
            size_t window_bytes = static_cast<size_t>(entry.end - address);
            if (window_bytes > kBatchBytes) {
                window_bytes = kBatchBytes;
            }
            const size_t copied =
                box::syscall_hook::read_self_memory(address, window, window_bytes);
            if (copied == 0) {
                // 这一页读不到（例如刚 munmap）：跳过整个窗口，继续看后面的映射。
                address += window_bytes;
                inspected += static_cast<int>(window_bytes / kPage);
                continue;
            }
            for (size_t offset = 0; offset + 12 <= copied; offset += kPage) {
                if (inspected >= kMaxPagesPerSweep) {
                    return false;
                }
                ++inspected;
                const auto *words = reinterpret_cast<const uint32_t *>(window + offset);
                if (words[0] != kStubWord0 || words[1] != kStubWord1 ||
                    words[2] != kStubWord2) {
                    continue;
                }
                patch_stub_page(address + offset,
                                static_cast<size_t>(entry.end - (address + offset)));
                ++patched;
            }
            address += window_bytes;
        }
        return true;
    });
    return patched;
}

// mprotect 与 pkey_mprotect 的共同部分：只看“这页要变成可执行吗”。x0=addr、
// x1=len、x2=prot 两个 syscall 完全一致（pkey 在第 4 个参数），所以不按号区分。
void handle_exec_grant(DobbyRegisterContext *context) {
    const int prot = static_cast<int>(context->general.regs.x2);
    if ((prot & PROT_EXEC) == 0 || (prot & PROT_WRITE) != 0) {
        return;
    }
    patch_stub_page(static_cast<uintptr_t>(context->general.regs.x0),
                    static_cast<size_t>(context->general.regs.x1));
}

// 静态 svc 站点的统一入口。
//
// 这里刻意与框架的 on_syscall_instruction 完全一致：crc 的所有处理函数
// （on_svc_mprotect / on_svc_openat / on_svc_openat2 / on_svc_newfstatat /
// on_svc_fstat / on_svc_statx / on_svc_pkey_mprotect）本来就是通过
// register_svc_observer 注册的观察者，dispatch_svc_observers 会把它们全部叫起来。
//
// 所以这个回调唯一的意义是「补上框架没装上的站点」：DobbyInstrument 对同一地址
// 只成功一次，我们抢在前面装上时，用与框架相同的分派逻辑继续工作，框架的其它
// 观察者（open 日志、exec-mem 扫描）也一个都不会丢。
void on_probe_svc_site(void *site, DobbyRegisterContext *context) {
    if (context == nullptr) {
        return;
    }
    const int number = static_cast<int>(context->general.regs.x8);

    // 没有任何模块登记过这个号：直接返回，relay 继续执行原指令（与框架一致）。
    if (!box::syscall_hook::is_syscall_intercepted(number)) {
        return;
    }

    if (number == static_cast<int>(__NR_mprotect)) {
        // mprotect 特有的 exec-mem 扫描（默认关闭，打开时由策略层决定是否动作）。
        box::syscall_hook::hooks::on_mprotect_syscall(site, context);
    }
    box::syscall_hook::dispatch_svc_observers(number, site, context);
}

// 我们自己已经处理过的站点。DobbyInstrument 对同一地址会失败，这里先挡一层，
// 免得每轮巡检都刷一条失败日志。
constexpr int kMaxPatchedSites = 256;
std::atomic<uintptr_t> g_patched_sites[kMaxPatchedSites];
std::atomic<int> g_patched_site_count{0};

// 表容量只有 256，可能被应用里成百上千个 svc 站点填满（满了之后新站点都记不下，
// 但安装流程仍在继续，每次仍要查一遍）。从尾部往前扫：新记录总在尾部，而正在
// 装的“新站点”多半是刚扫到的相邻地址，尾部命中更快；没命中也要扫完（地址可能
// 出现在任意位置）。
bool site_already_patched(uintptr_t site) {
    const int count = std::min(g_patched_site_count.load(std::memory_order_acquire),
                               kMaxPatchedSites);
    if (count == 0) {
        return false;
    }
    for (int i = count - 1; i >= 0; --i) {
        if (g_patched_sites[i].load(std::memory_order_relaxed) == site) {
            return true;
        }
    }
    return false;
}

void remember_patched_site(uintptr_t site) {
    const int index = g_patched_site_count.load(std::memory_order_relaxed);
    if (index >= kMaxPatchedSites) {
        return;
    }
    g_patched_sites[index].store(site, std::memory_order_relaxed);
    g_patched_site_count.store(index + 1, std::memory_order_release);
}

// scan_exec_ranges 的 visitor 是裸函数指针、没有 userdata 透传，所以计数只能
// 放在这里。巡检线程与 dlopen 返回点线程都会走镜像/插桩这条路，因此这一族
// 状态（去重表、计数、已patch站点表）统一由 g_instrument_mutex 串起来。
int g_sites_instrumented = 0;

std::recursive_mutex g_instrument_mutex;

bool collect_svc_site(const char * /*source*/, int syscall_number, void *site) {
    if (site == nullptr) {
        return true;
    }
    // 号码过滤必须放行 -1：检测方的 raw_syscall6() 把 syscall 号放在 x8 寄存器里
    // （`register long x8 __asm__("x8") = nr`），静态解不出号。真正关心的号在
    // on_probe_svc_site() 里按 context->regs.x8 运行期分派。
    //
    // mprotect / pkey_mprotect 也要装：跳板只有在“转成 r-x 的那一刻”能被同步
    // 改写，这是唯一确定性的时机（轮询赢不了建页到首次调用之间的几十条指令）。
    if (syscall_number >= 0 &&
        syscall_number != static_cast<int>(__NR_mprotect) &&
        syscall_number != static_cast<int>(__NR_pkey_mprotect) &&
        syscall_number != static_cast<int>(__NR_openat) &&
        syscall_number != static_cast<int>(__NR_openat2) &&
        syscall_number != static_cast<int>(__NR_newfstatat) &&
        syscall_number != static_cast<int>(__NR_fstat) &&
        syscall_number != static_cast<int>(__NR_statx)) {
        return true;
    }

    const uintptr_t address = reinterpret_cast<uintptr_t>(site);
    if ((address & 3u) != 0 || site_already_patched(address)) {
        return true;
    }

    // Dobby 的 16 字节补丁会整段吃掉页内代码，装之前必须确认：
    //   1. 这 16 字节确实落在一个可读可执行的映射里；
    //   2. patch 不会越过当前函数（svc 站点在函数内部，只有 ret/br/b 才算结束；
    //      这里不能用 is_short_function_head：svc 后面紧跟 cmn/b.hi/ret 是常态，
    //      用它会把绝大多数站点误判成短函数而全部跳过）；
    //   3. 这一页能被 mprotect 成可写（MAP_SHARED 只读文件映射会 EACCES，而 Dobby
    //      的 memcpy 不检查返回值，硬写就是 SIGSEGV）。
    box::syscall_hook::MemoryRangeState window;
    if (!box::syscall_hook::query_memory_range(address, 16, &window) ||
        !window.fully_mapped || !window.all_executable || !window.all_readable) {
        return true;
    }
    uint32_t head[4] = {};
    if (box::syscall_hook::read_self_memory(address, head, sizeof(head)) != sizeof(head)) {
        return true;
    }
    if (has_terminator_in_head(head)) {
        return true;
    }
    if (!box::syscall_hook::prepare_code_page_for_patch(address)) {
        return true;
    }
    // Dobby 之后会把改写到的每一页强行改成 r-x 且不还原；先记下原权限，装完补回去。
    // 16 字节补丁可能跨页，所以按页记而不是只记站点所在的那一页。
    box::syscall_hook::CodePageProtection pages[2] = {};
    const size_t page_count = box::syscall_hook::capture_code_pages(address, 16, pages, 2);

    // 框架可能已经装过（我们的观察者照样会被调用），Dobby 会返回失败。
    // 无论成功失败都记下来：成功的不必重装，失败的每轮重试也只会白刷日志
    // （框架已经装上的情况下，我们的 svc 观察者本来就会被调用）。
    int result = RT_FAILED;
    {
        // Dobby 的补丁内存池不是线程安全的，必须和框架的安装路径共用同一把锁。
        box::syscall_hook::PatchGuard guard;
        result = DobbyInstrument(site, on_probe_svc_site);
    }
    // Dobby 会把目标页强行改成 r-x 且不还原：原本可写的页（JIT / Mod 的
    // direct-patch 代码）之后自写就会崩，这里补回插桩前的原权限。
    if (page_count != 0) {
        box::syscall_hook::restore_code_pages(pages, page_count);
    }
    remember_patched_site(address);
    if (result == RT_SUCCESS) {
        ++g_sites_instrumented;
    }
    return true;
}

// 已经扫过的库路径：同一个 so 只扫一次（扫描要逐块读整个可执行段，很贵）。
// 之后新 dlopen 进来的库会出现在 maps 里，下一轮自然会补上。
std::vector<std::string> g_scanned_libraries;

size_t instrumented_library_count() {
    std::lock_guard<std::recursive_mutex> lock(g_instrument_mutex);
    return g_scanned_libraries.size();
}

// 单个库的完整处理：先入镜像表，再把它的 svc 站点装上。返回装上的站点数。
//
// 顺序是硬性的：对应用 so 的可执行段做 Dobby 改写之后，检测方只要把「磁盘上的
// so」与自己映射进来的活内存逐段比对，就能直接报出「可执行段被改写」——它甚至
// 不需要读 /proc/self/mem。唯一的出路是让**磁盘侧也读到活内存的字节**，所以
// 插桩之前必须先把该 so 注册进镜像表（add_image_module 追加区间并发布新表），
// 之后它被 open 时就会被换成镜像文件。
int instrument_library(const std::string &path) {
    std::vector<box::syscall_hook::ExecRange> ranges;
    if (!box::syscall_hook::collect_loaded_library_ranges(path, &ranges) || ranges.empty()) {
        return 0;
    }

    // 巡检线程与 dlopen 返回点线程都会调到这里，去重表与计数都需要串行化。
    std::lock_guard<std::recursive_mutex> lock(g_instrument_mutex);

    // 记下来再扫：扫描期间可能又触发 dlopen，避免重入同一路径。
    if (std::find(g_scanned_libraries.begin(), g_scanned_libraries.end(), path) ==
        g_scanned_libraries.end()) {
        g_scanned_libraries.push_back(path);
    }

    if (add_image_module(path.c_str()) == SIZE_MAX) {
        LOGD("crc: unable to mirror instrumented library %s", path.c_str());
    }

    g_sites_instrumented = 0;
    box::syscall_hook::scan_exec_ranges(path.c_str(), ranges, &collect_svc_site);
    return g_sites_instrumented;
}

// 新库加载完成（dlopen 返回点，同步、在调用方线程上）时的处理。
//
// 检测方是 Java 侧 System.loadLibrary 进来的，它的检测入口是 JNI 方法。所以时间线
// 是：linker 映射 so → 跑 so 的 constructor（Android 在 dlopen 内部做）→ dlopen
// 返回到调用方 → JNI 注册 → Java 调 native 方法 → 检测开始。本函数就挂在第一步
// 之后的那条返回点上，比起巡检线程（最早 5ms 一轮、还可能被调度推后）要确定得多，
// 而且完全不赌调度：只要这里把 mprotect svc 站点装上，检测方后面建匿名跳板的那次
// mprotect 就会在执行前同步把跳板页改写成 gate。
void on_library_loaded(const char *path) {
    if (path == nullptr || path[0] == '\0') {
        return;
    }
    if (image_module_count() == 0) {
        return;
    }
    const std::string module = box::syscall_hook::strip_deleted_suffix(path);
    if (!box::syscall_hook::is_app_so_path(module.c_str())) {
        return;
    }

    // 去重表与巡检线程共用，先查一遍再交给 instrument_library（那里会再查一次，
    // 有锁兜底，重复进来也只会白扫一遍可执行段，不会写坏表）。
    {
        std::lock_guard<std::recursive_mutex> lock(g_instrument_mutex);
        if (std::find(g_scanned_libraries.begin(), g_scanned_libraries.end(), module) !=
            g_scanned_libraries.end()) {
            return;
        }
    }

    const int sites = instrument_library(module);
    if (sites > 0) {
        LOGI("crc: instrumented %d syscall site(s) in %s at load time", sites,
             module.c_str());
    }

    // linker 在 dlopen 内部就跑完了这个 so 的 constructor，所以如果它是在构造期
    // 建跳板的，那页现在已经存在了 —— 这一次巡检不是「提前预防」而是「立刻补上」，
    // 必须做。成本很低（只有几十个小映射，一次 16KB 窗口比对）。
    const int stubs = sweep_anonymous_stubs();
    if (stubs > 0) {
        LOGI("crc: redirected %d anonymous syscall stub page(s) after loading %s", stubs,
             module.c_str());
    }
}

int instrument_probe_modules() {
    if (image_module_count() == 0) {
        return 0;
    }

    // 先只看 maps 里是不是出现了“还没扫过的应用 so”。
    //
    // 巡检线程每轮都会调这个函数，而 for_each_maps_entry 每次要重读几十 KB 的
    // maps 并逐行解析。绝大多数轮次里并没有新库，所以把收集门槛降到“只做路径
    // 判定 + 去重比对”，一旦发现新路径才走一次完整解析、收集它的可执行段。
    //
    // 去重表同时被 dlopen 返回点线程追加，遍历期间不能直接读原表：先拍一份快照
    // （拷贝几十个字符串，远比每轮对 maps 循环反复加锁便宜）。
    std::vector<std::string> scanned;
    {
        std::lock_guard<std::recursive_mutex> lock(g_instrument_mutex);
        scanned = g_scanned_libraries;
    }

    std::vector<std::string> pending;
    box::syscall_hook::for_each_maps_entry([&](const box::syscall_hook::MapsEntry &entry) {
        if (entry.path[0] != '/') {
            return true;
        }
        if (!box::syscall_hook::is_app_so_path(entry.path)) {
            return true;
        }
        const std::string path = box::syscall_hook::strip_deleted_suffix(entry.path);
        if (std::find(scanned.begin(), scanned.end(), path) != scanned.end()) {
            return true;
        }
        if (std::find(pending.begin(), pending.end(), path) != pending.end()) {
            return true;
        }
        pending.push_back(path);
        return true;
    });

    int instrumented = 0;
    for (const std::string &path : pending) {
        instrumented += instrument_library(path);
    }
    return instrumented;
}

void stub_watchdog_main() {
    // 两层职责，节奏不同：
    //
    //   1. 静态 svc 站点插桩（主路径，确定性）：只要检测方 so 里的 mprotect 站点
    //      装上，它建跳板的那次 mprotect 就会在**执行前**同步触发改写，完全不靠
    //      时序。新 so 会在 dlopen 之后出现在 maps 里，所以这一步要经常重试
    //      （去重表保证同一库只扫一次，所以多数轮次只是解析 maps）。
    //
    //   2. 匿名页巡检（后备）：站点插桩失败时（短函数、页不可写、Dobby 被占用）
    //      还能靠它兜住。它要逐页 process_vm_readv，代价明显高于第 1 步，所以
    //      只在没找到任何可插桩 so 的早期密集跑，之后降到低频。
    //
    // 节奏是这套机制唯一的弱点：检测方的 so 被 dlopen 之后往往**几十毫秒**就
    // 在自己的线程里建跳板、发 openat2，而它建跳板到首次调用之间只隔几十条
    // 指令 —— 轮询抓不到那个窗口，只能抢在它执行之前把站点装上。因此早期必须
    // 足够密集：前 3 秒 5ms 一轮（≈600 轮），之后 20ms 到 30 秒，再退到 100ms /
    // 1 秒长期兜底。每轮只是一次 maps 解析加一次去重比对，代价可以接受。
    int since_sweep = 0;
    for (int round = 0;; ++round) {
        if (image_module_count() != 0) {
            const size_t libraries_before = instrumented_library_count();
            const int sites = instrument_probe_modules();
            if (sites > 0) {
                LOGI("crc: watchdog instrumented %d application so syscall site(s)", sites);
            }

            // 刚扫到新库就立刻巡检一次匿名跳板页：新库的 constructor 很可能刚建好
            // 跳板，这时候它是唯一还能被观察到的时机。
            const bool found_new_library = instrumented_library_count() != libraries_before;
            if (found_new_library) {
                since_sweep = 0;
                const int stubs = sweep_anonymous_stubs();
                if (stubs > 0) {
                    LOGI("crc: watchdog redirected %d anonymous syscall stub page(s)", stubs);
                }
            }

            // 站点已经装上的库不需要再扫，此时巡检可以降到每 5 轮一次（主路径已经
            // 是确定性的 mprotect 拦截）；一个库都没装上说明主路径不可用，这时必须
            // 靠巡检兜底，改成每轮都跑。早期（站点还没铺开）同样每轮都跑。
            ++since_sweep;
            const bool early = round < 600;
            const int sweep_interval =
                (early || instrumented_library_count() == 0) ? 1 : 5;
            if (since_sweep >= sweep_interval) {
                since_sweep = 0;
                const int stubs = sweep_anonymous_stubs();
                if (stubs > 0) {
                    LOGI("crc: watchdog redirected %d anonymous syscall stub page(s)", stubs);
                }
            }
        }

        struct timespec delay {};
        if (round < 600) {
            delay.tv_sec = 0;
            delay.tv_nsec = 5000000L;  // 5ms，前 3 秒
        } else if (round < 2100) {
            delay.tv_sec = 0;
            delay.tv_nsec = 20000000L;  // 20ms，3s ~ 30s
        } else if (round < 3000) {
            delay.tv_sec = 0;
            delay.tv_nsec = 100000000L;  // 100ms，30s ~ 2min
        } else {
            delay.tv_sec = 1;
            delay.tv_nsec = 0;
        }
        raw_syscall6(__NR_nanosleep, reinterpret_cast<long>(&delay), 0, 0, 0, 0, 0);
    }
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
    handle_exec_grant(context);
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
    const char *real = register_module_path(module);
    if (real == nullptr) {
        return;
    }

    context->general.regs.x1 = reinterpret_cast<uint64_t>(real);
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
    const char *real = register_module_path(module);
    if (real == nullptr) {
        return;
    }

    const uint64_t stat_buffer = context->general.regs.x1;
    context->general.regs.x8 = static_cast<uint64_t>(__NR_newfstatat);
    context->general.regs.x0 = static_cast<uint64_t>(AT_FDCWD);
    context->general.regs.x1 = reinterpret_cast<uint64_t>(real);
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
    const char *real = register_module_path(module);
    if (real == nullptr) {
        return;
    }

    // x2 是 flags（清掉，因为路径换成了绝对路径），x3（mask）原样保留。
    context->general.regs.x0 = static_cast<uint64_t>(AT_FDCWD);
    context->general.regs.x1 = reinterpret_cast<uint64_t>(real);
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
    handle_exec_grant(context);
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
                const char *real = register_module_path(module);
                if (real != nullptr) {
                    return raw_syscall6(__NR_newfstatat, AT_FDCWD,
                                        reinterpret_cast<long>(real), a2, 0, 0, 0);
                }
            }
        }
    } else if (nr == __NR_fstat) {
        const size_t module = resolve_fd_module(static_cast<int>(a0));
        if (module != SIZE_MAX) {
            const char *real = register_module_path(module);
            if (real != nullptr) {
                return raw_syscall6(__NR_newfstatat, AT_FDCWD,
                                    reinterpret_cast<long>(real), a1, 0, 0, 0);
            }
        }
    } else if (nr == __NR_statx) {
        // statx(dirfd, path, flags, mask, statx*)：只改写 fd 身份查询这一种。
        const auto *path = reinterpret_cast<const char *>(a1);
        if ((static_cast<int>(a2) & AT_EMPTY_PATH) != 0 &&
            (path == nullptr || path[0] == '\0')) {
            const size_t module = resolve_fd_module(static_cast<int>(a0));
            if (module != SIZE_MAX) {
                const char *real = register_module_path(module);
                if (real != nullptr) {
                    return raw_syscall6(nr, AT_FDCWD, reinterpret_cast<long>(real), 0,
                                        a3, a4, a5);
                }
            }
        }
    } else if (nr == __NR_getdents64) {
        // getdents64(fd, dirp, count)：先让内核把目录项写进调用方的缓冲，再把其中
        // “镜像容器目录 / 镜像文件”的记录原地删掉。
        //
        // 这一步不能在 libc 层做：检测方用内联 svc 直接 syscall，libc 的
        // getdents64 hook 完全看不到。而“递归枚举应用目录找可疑文件”是它最省事
        // 的检出手法——不需要知道文件名，也不需要读内容，只看存在性。
        //
        // 整批全被隐藏时不能直接返回 0：那是 EOF 语义，调用方的目录枚举会就此
        // 结束，后面的真实条目一起丢掉。补读几轮，用尽才当 EOF（理由同
        // io/hooks_dir.cpp 的 hooked_getdents64）。
        if (a1 == 0) {
            return raw_syscall6(nr, a0, a1, a2, a3, a4, a5);
        }
        for (int attempt = 0; attempt <= box::io::kDirentFilterRetries; ++attempt) {
            const long result = raw_syscall6(nr, a0, a1, a2, a3, a4, a5);
            if (result <= 0) {
                return result;
            }
            const size_t kept = box::io::filter_dirent_buffer(
                reinterpret_cast<void *>(a1), static_cast<size_t>(result));
            if (kept != 0) {
                return static_cast<long>(kept);
            }
        }
        return 0;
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

    // 观察者只覆盖“检测方 so 恰好被 syscall 模块扫描过”这一种情况。检测方完全
    // 可以绕开：它要么在扫描之前就建好跳板，要么 so 本身没被扫到。这里起一个
    // 自带的巡检线程兜住这两种情况（见文件顶部注释）。
    //
    // 更关键的是下面这条同步通知：它跑在 dlopen 返回点所在的线程上，也就是
    // “so 已经映射完成、而调用方（Java 侧）才刚刚拿到句柄”的那一刻。检测方是
    // System.loadLibrary 进来的，从这里到它真正开始检测还隔着 JNI 注册与一次
    // Java 调用；在这个窗口里装好 svc 站点就足够，而且完全不赌调度。
    if (!box::syscall_hook::register_library_load_observer(&on_library_loaded)) {
        LOGW("crc: unable to register the library load observer; "
             "instrumentation relies on the watchdog alone");
    }

    // 已经加载好的库（含注入前就映射进来的检测方 so）立刻同步扫一遍，不等巡检
    // 线程的第一轮：从注入完成到业务调用之间可能只隔几毫秒。
    const int initial_sites = instrument_probe_modules();
    if (initial_sites > 0) {
        LOGI("crc: instrumented %d syscall site(s) in already loaded libraries",
             initial_sites);
    }

    try {
        std::thread(stub_watchdog_main).detach();
        LOGI("crc: anonymous stub watchdog started");
    } catch (...) {
        LOGW("crc: unable to start the anonymous stub watchdog");
    }
    return any;
}

bool svc_bridge_installed() {
    return g_installed.load(std::memory_order_acquire);
}

}  // namespace box::crc
