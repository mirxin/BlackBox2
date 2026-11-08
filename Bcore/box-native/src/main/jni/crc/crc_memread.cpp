#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_memread.h"

#include <fcntl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "crc_image.h"
#include "crc_snapshot.h"
#include "hide/map_hider.h"
#include "hook/hook_slot.h"
#include "hook/libc/libc_hook.h"
#include "log.h"

namespace box::crc {
namespace {

// ---------------------------------------------------------------------------
// 函数指针
// ---------------------------------------------------------------------------

using ReadFn = ssize_t (*)(int, void *, size_t);
using CloseFn = int (*)(int);
using ReadvFn = ssize_t (*)(int, const struct iovec *, int);
using Pread64Fn = ssize_t (*)(int, void *, size_t, off64_t);
using PreadFn = ssize_t (*)(int, void *, size_t, off_t);
using PreadvFn = ssize_t (*)(int, const struct iovec *, int, off_t);
using Preadv64Fn = ssize_t (*)(int, const struct iovec *, int, off64_t);
using ProcessVmReadvFn = ssize_t (*)(pid_t, const struct iovec *, unsigned long,
                                     const struct iovec *, unsigned long, unsigned long);
using PtraceFn = long (*)(int, pid_t, void *, void *);

box::hook::HookSlot<ReadFn> g_read;
box::hook::HookSlot<CloseFn> g_close;
box::hook::HookSlot<ReadvFn> g_readv;
box::hook::HookSlot<Pread64Fn> g_pread64;
box::hook::HookSlot<PreadFn> g_pread;
box::hook::HookSlot<PreadvFn> g_preadv;
box::hook::HookSlot<Preadv64Fn> g_preadv64;
box::hook::HookSlot<ProcessVmReadvFn> g_process_vm_readv;
box::hook::HookSlot<PtraceFn> g_ptrace;

std::atomic<bool> g_installed{false};

// 是否每个模块都已经建立镜像容器。
//
// 只有没有容器的模块才需要内存侧伪装：sanitize_memory 对 image_container_active()
// 的模块一律跳过（两个方向的伪装必须讲同一个故事，见 crc_image.cpp 的说明）。
// 因此当所有模块的容器都就绪时，下面这一整套 libc inline hook 不会改变任何一次
// 读取的结果，却会在 libc 的可执行段里留下 12/16 字节的入口补丁 —— 那正是检测方
// 「可执行段被改写」能抓到的东西。宁可不装。
//
// 判定前先补一次 ensure_image_container：容器可能在更早的 preload 阶段因为拿不到
// 可写目录而失败，等到应用自己的 so 进了 maps、包名目录能从 maps 反推出来之后
// 就能建成。此时若还装那套 hook，等容器就绪它就成了纯负担。
bool every_module_has_container() {
    const size_t count = image_module_count();
    if (count == 0) {
        return false;
    }
    bool all_ready = true;
    for (size_t i = 0; i < count; ++i) {
        if (image_container_active(i)) {
            continue;
        }
        ensure_image_container(i);
        if (!image_container_active(i)) {
            all_ready = false;
        }
    }
    return all_ready;
}

// ---------------------------------------------------------------------------
// /proc/<pid>/mem 的 fd 识别
// ---------------------------------------------------------------------------
//
// 判定的顺序刻意做成“先看地址、再看 fd”：
//
//   - 读到的地址（read 用当前偏移倒推、pread 用显式偏移）不在任何镜像区间里时，
//     连 fd 都不用看，直接返回。普通文件的读取走的就是这条路径，热路径上没有
//     任何额外系统调用。
//   - 只有地址正好落在某个模块只读段里（检测方读 /proc/self/mem 的典型形态），
//     才确认这个 fd 是不是本进程的 mem fd。
//
// 这样既避免了“每个普通文件 fd 都要 readlink 一次”的性能灾难，也不会因为 fd
// 号复用而漏判：命中区间时若缓存说“不是 mem”，会重新 readlink 确认一次。
//
// 这里所有路径都用裸系统调用：io 模块 hook 了 readlinkat/open 等路径函数，
// 走 libc 会被重定向，导致判断错误。

enum FdState : uint8_t {
    kFdUnknown = 0,
    kFdOther = 1,
    kFdSelfMem = 2,
};

constexpr int kFdTableSize = 4096;

std::atomic<uint8_t> g_fd_state[kFdTableSize] = {};

std::atomic<pid_t> g_self_pid{0};

pid_t self_pid() {
    pid_t pid = g_self_pid.load(std::memory_order_relaxed);
    if (pid == 0) {
        pid = static_cast<pid_t>(syscall(__NR_getpid));
        g_self_pid.store(pid, std::memory_order_relaxed);
    }
    return pid;
}

// path 形如：
//   /proc/<pid>/mem
//   /proc/self/mem
//   /proc/thread-self/mem
//   /proc/<pid>/task/<tid>/mem
// 只接受 pid 等于本进程的写法。
bool path_is_self_mem(const char *path) {
    static const char kProcPrefix[] = "/proc/";
    if (path == nullptr || strncmp(path, kProcPrefix, sizeof(kProcPrefix) - 1) != 0) {
        return false;
    }
    const char *tail = strrchr(path, '/');
    if (tail == nullptr || strcmp(tail, "/mem") != 0) {
        return false;
    }
    const char *cursor = path + sizeof(kProcPrefix) - 1;
    if (strncmp(cursor, "self/", 5) == 0) {
        return true;
    }
    if (strncmp(cursor, "thread-self/", 12) == 0) {
        return true;
    }
    char *end = nullptr;
    const long pid = strtol(cursor, &end, 10);
    if (end == cursor) {
        return false;
    }
    return pid == static_cast<long>(self_pid());
}

bool classify_fd(int fd) {
    if (fd < 0) {
        return false;
    }
    char link[64];
    const int written = snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(link)) {
        return false;
    }
    char target[256];
    const long n = syscall(__NR_readlinkat, AT_FDCWD, link, target, sizeof(target) - 1);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(target)) {
        return false;
    }
    target[n] = '\0';
    return path_is_self_mem(target);
}

// 只在“地址已经命中镜像区间”时调用，因此这里可以放心地做一次 readlink。
bool confirm_self_mem_fd(int fd) {
    if (fd < 0) {
        return false;
    }
    if (fd < kFdTableSize && g_fd_state[fd].load(std::memory_order_relaxed) == kFdSelfMem) {
        return true;
    }
    const bool mem = classify_fd(fd);
    if (fd < kFdTableSize) {
        g_fd_state[fd].store(mem ? kFdSelfMem : kFdOther, std::memory_order_relaxed);
    }
    return mem;
}

// close 时失效分类缓存，防止 fd 号复用后把普通 fd 当成 /proc/<pid>/mem。
void on_fd_close(int fd) {
    if (fd < 0 || fd >= kFdTableSize) {
        return;
    }
    g_fd_state[fd].store(kFdUnknown, std::memory_order_relaxed);
}

// 地址命中镜像区间之后，再确认这个 fd 确实是本进程的 mem fd。
bool read_targets_image(int fd, size_t length, uintptr_t address) {
    if (!touches_image(address, length)) {
        return false;
    }
    return confirm_self_mem_fd(fd);
}

// ---------------------------------------------------------------------------
// 缓冲区处理
// ---------------------------------------------------------------------------

// 已排好序的 iovec 链：从 address 开始，把前 length 个字节依序映射到各 iov。
void sanitize_local_iovecs(const struct iovec *iov, int iovcnt, uintptr_t address, size_t length) {
    size_t remaining = length;
    uintptr_t cursor = address;
    for (int i = 0; i < iovcnt && remaining > 0; ++i) {
        if (iov[i].iov_base == nullptr || iov[i].iov_len == 0) {
            continue;
        }
        const size_t chunk = std::min(remaining, static_cast<size_t>(iov[i].iov_len));
        sanitize_memory(cursor, iov[i].iov_base, chunk);
        cursor += chunk;
        remaining -= chunk;
    }
}

// read()/readv() 之后：用当前文件偏移倒推出这次读取的起始地址。
void sanitize_current_offset(int fd, void *buffer, size_t length) {
    const long long position = static_cast<long long>(syscall(__NR_lseek, fd, 0, SEEK_CUR));
    if (position < 0 || static_cast<unsigned long long>(position) < length) {
        return;
    }
    const uintptr_t address = static_cast<uintptr_t>(position - static_cast<long long>(length));
    if (!read_targets_image(fd, length, address)) {
        return;
    }
    sanitize_memory(address, buffer, length);
}

// ---------------------------------------------------------------------------
// hooked read / readv / close
// ---------------------------------------------------------------------------

// 只在 hide 模块的 read hook 不存在时安装（正常情况下 crc 通过 read sink
// 复用 map_hider 的 hook，避免对同一地址二次 DobbyHook）。
ssize_t hooked_read(int fd, void *buffer, size_t count) {
    ReadFn real = g_read.get();
    const ssize_t n = real != nullptr ? real(fd, buffer, count)
                                      : static_cast<ssize_t>(syscall(__NR_read, fd, buffer, count));
    if (n > 0) {
        sanitize_current_offset(fd, buffer, static_cast<size_t>(n));
    }
    return n;
}

ssize_t hooked_readv(int fd, const struct iovec *iov, int iovcnt) {
    ReadvFn real = g_readv.get();
    const ssize_t n = real != nullptr ? real(fd, iov, iovcnt)
                                      : static_cast<ssize_t>(syscall(__NR_readv, fd, iov, iovcnt));
    if (n <= 0 || iov == nullptr || iovcnt <= 0) {
        return n;
    }
    const long long position = static_cast<long long>(syscall(__NR_lseek, fd, 0, SEEK_CUR));
    if (position < 0 || static_cast<unsigned long long>(position) < static_cast<size_t>(n)) {
        return n;
    }
    const uintptr_t address = static_cast<uintptr_t>(position - static_cast<long long>(n));
    if (!read_targets_image(fd, static_cast<size_t>(n), address)) {
        return n;
    }
    sanitize_local_iovecs(iov, iovcnt, address, static_cast<size_t>(n));
    return n;
}

int hooked_close(int fd) {
    CloseFn real = g_close.get();
    on_fd_close(fd);
    return real != nullptr ? real(fd) : static_cast<int>(syscall(__NR_close, fd));
}

// hide 模块在非 maps fd 读完后回调这里。fd 偏移已经前进了 length。
void on_read_sink(int fd, void *buffer, size_t length) {
    if (!g_installed.load(std::memory_order_acquire) || length == 0) {
        return;
    }
    sanitize_current_offset(fd, buffer, length);
}

// ---------------------------------------------------------------------------
// pread / preadv
// ---------------------------------------------------------------------------

ssize_t hooked_pread64(int fd, void *buffer, size_t count, off64_t offset) {
    Pread64Fn real = g_pread64.get();
    const ssize_t n = real != nullptr
                          ? real(fd, buffer, count, offset)
                          : static_cast<ssize_t>(syscall(__NR_pread64, fd, buffer, count, offset));
    if (n > 0 && offset >= 0 &&
        read_targets_image(fd, static_cast<size_t>(n), static_cast<uintptr_t>(offset))) {
        sanitize_memory(static_cast<uintptr_t>(offset), buffer, static_cast<size_t>(n));
    }
    return n;
}

ssize_t hooked_pread(int fd, void *buffer, size_t count, off_t offset) {
    PreadFn real = g_pread.get();
    const ssize_t n = real != nullptr
                          ? real(fd, buffer, count, offset)
                          : static_cast<ssize_t>(syscall(__NR_pread64, fd, buffer, count, offset));
    if (n > 0 && offset >= 0 &&
        read_targets_image(fd, static_cast<size_t>(n),
                           static_cast<uintptr_t>(static_cast<uint64_t>(offset)))) {
        sanitize_memory(static_cast<uintptr_t>(static_cast<uint64_t>(offset)), buffer,
                        static_cast<size_t>(n));
    }
    return n;
}

ssize_t hooked_preadv64(int fd, const struct iovec *iov, int iovcnt, off64_t offset) {
    Preadv64Fn real = g_preadv64.get();
    const ssize_t n =
        real != nullptr ? real(fd, iov, iovcnt, offset)
                        : static_cast<ssize_t>(syscall(__NR_preadv, fd, iov, iovcnt, offset));
    if (n > 0 && offset >= 0 && iov != nullptr && iovcnt > 0 &&
        read_targets_image(fd, static_cast<size_t>(n), static_cast<uintptr_t>(offset))) {
        sanitize_local_iovecs(iov, iovcnt, static_cast<uintptr_t>(offset), static_cast<size_t>(n));
    }
    return n;
}

ssize_t hooked_preadv(int fd, const struct iovec *iov, int iovcnt, off_t offset) {
    PreadvFn real = g_preadv.get();
    const ssize_t n =
        real != nullptr ? real(fd, iov, iovcnt, offset)
                        : static_cast<ssize_t>(syscall(__NR_preadv, fd, iov, iovcnt, offset));
    if (n > 0 && offset >= 0 && iov != nullptr && iovcnt > 0 &&
        read_targets_image(fd, static_cast<size_t>(n),
                           static_cast<uintptr_t>(static_cast<uint64_t>(offset)))) {
        sanitize_local_iovecs(iov, iovcnt,
                              static_cast<uintptr_t>(static_cast<uint64_t>(offset)),
                              static_cast<size_t>(n));
    }
    return n;
}

// ---------------------------------------------------------------------------
// process_vm_readv
// ---------------------------------------------------------------------------

ssize_t hooked_process_vm_readv(pid_t pid, const struct iovec *local, unsigned long local_count,
                                const struct iovec *remote, unsigned long remote_count,
                                unsigned long flags) {
    ProcessVmReadvFn real = g_process_vm_readv.get();
    const ssize_t n = real != nullptr
                          ? real(pid, local, local_count, remote, remote_count, flags)
                          : static_cast<ssize_t>(
                                syscall(__NR_process_vm_readv, pid, local, local_count, remote,
                                        remote_count, flags));
    if (n <= 0 || pid != self_pid() || local == nullptr || remote == nullptr) {
        return n;
    }

    // kernel 按 iovec 顺序把 remote 的第 i 段拷到 local 的对应位置；这里按
    // 同样的顺序重建 (remote 地址, local 地址) 对，只处理实际返回的 n 字节。
    size_t remaining = static_cast<size_t>(n);
    size_t li = 0;
    size_t ri = 0;
    size_t local_offset = 0;
    size_t remote_offset = 0;
    while (remaining > 0) {
        while (li < local_count && local_offset >= local[li].iov_len) {
            ++li;
            local_offset = 0;
        }
        while (ri < remote_count && remote_offset >= remote[ri].iov_len) {
            ++ri;
            remote_offset = 0;
        }
        if (li >= local_count || ri >= remote_count) {
            break;
        }
        if (local[li].iov_base == nullptr || remote[ri].iov_base == nullptr) {
            break;
        }
        const size_t chunk = std::min(
            {remaining, static_cast<size_t>(local[li].iov_len) - local_offset,
             static_cast<size_t>(remote[ri].iov_len) - remote_offset});
        if (chunk == 0) {
            break;
        }
        auto *destination = static_cast<uint8_t *>(local[li].iov_base) + local_offset;
        const auto source = reinterpret_cast<uintptr_t>(remote[ri].iov_base) + remote_offset;
        sanitize_memory(source, destination, chunk);
        local_offset += chunk;
        remote_offset += chunk;
        remaining -= chunk;
    }
    return n;
}

// ---------------------------------------------------------------------------
// ptrace
// ---------------------------------------------------------------------------

long hooked_ptrace(int request, pid_t pid, void *address, void *data) {
    PtraceFn real = g_ptrace.get();
    const long result = real != nullptr ? real(request, pid, address, data)
                                        : static_cast<long>(syscall(__NR_ptrace, request, pid,
                                                                    address, data));
    if (data == nullptr || pid != self_pid()) {
        return result;
    }
    if (request != PTRACE_PEEKDATA && request != PTRACE_PEEKTEXT) {
        return result;
    }
    // bionic 的 ptrace() 包装成功时返回 0，并把读到的字写进 *data；
    // 失败返回 -1。只在明确的成功路径上改写，避免踩到未初始化的字。
    if (result != 0) {
        return result;
    }
    long word = 0;
    memcpy(&word, data, sizeof(word));
    sanitize_memory(reinterpret_cast<uintptr_t>(address), &word, sizeof(word));
    memcpy(data, &word, sizeof(word));
    return result;
}

}  // namespace

void install_memory_hooks() {
    if (g_installed.load(std::memory_order_acquire)) {
        return;
    }
    if (image_range_count() == 0) {
        LOGW("crc: no disk image ranges, memory hooks are not installed");
        return;
    }

    // 所有模块的镜像容器都已就绪时，这一层对任何一次读取都不产生效果：容器就绪的
    // 模块会被 sanitize_memory 整个跳过（见 crc_image.cpp 的长注释，内存侧必须保持
    // 活内存）。也就是说，装了也只是白装，代价却是在 libc 的**可执行段**里留下
    // read / pread / pread64 / preadv / preadv64 / readv 的函数入口补丁 —— 检测方
    // 按 maps 区间逐段做 CRC 时，那些补丁本身就构成「可执行段被改写」。
    //
    // 磁盘侧的镜像才是讲这个故事的正确位置（内容就是活内存），内存侧不需要参与。
    // 只有确实存在「容器建不起来」的模块时才需要这层兜底：那时磁盘侧没法伪装，
    // 只能退而把读到的内存换成磁盘字节，两边才一致。
    if (every_module_has_container()) {
        LOGI("crc: every module has an image container, memory-read hooks are not needed");
        return;
    }

    box::hook::libc::Installer installer("libc.so");
    if (!installer.valid()) {
        LOGE("crc: libc hook installer unavailable");
        return;
    }

    size_t installed = 0;
    auto hook = [&](const char *symbol, auto replacement, auto &slot) {
        if (installer.hook(symbol, replacement, slot)) {
            ++installed;
        }
    };

    hook("pread64", hooked_pread64, g_pread64);
    hook("pread", hooked_pread, g_pread);
    hook("preadv64", hooked_preadv64, g_preadv64);
    hook("preadv", hooked_preadv, g_preadv);
    hook("readv", hooked_readv, g_readv);
    hook("process_vm_readv", hooked_process_vm_readv, g_process_vm_readv);
    hook("ptrace", hooked_ptrace, g_ptrace);

    // read(/proc/self/mem) 走 hide 模块已有的 read hook：它把“不是 maps 的读取”
    // 原样透传，我们只需要在透传完成后看一眼缓冲区。若 hide 模块没有装上
    // read hook（或根本没注册），再退回自己 hook read。
    if (box::hide::has_map_read_hook()) {
        box::hide::set_read_sink(&on_read_sink);
        LOGD("crc: attached read sink to hide map_hider");
    } else {
        hook("read", hooked_read, g_read);
        LOGW("crc: hide map_hider read hook missing, installed own read hook");
    }

    // fd 分类缓存的失效依赖 close hook。
    if (box::hide::has_fd_close_hook()) {
        box::hide::set_fd_close_sink(&on_fd_close);
    } else {
        hook("close", hooked_close, g_close);
        LOGW("crc: hide map_hider close hook missing, installed own close hook");
    }

    g_installed.store(true, std::memory_order_release);
    LOGI("crc: %zu memory-read hook(s) installed", installed);
}

bool memory_hooks_installed() {
    return g_installed.load(std::memory_order_acquire);
}

}  // namespace box::crc
