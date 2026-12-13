#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "hide/hide.h"
#include "hook/hook.h"
#include "log.h"

// C: 旧实现是 `namespace box { namespace { ... } }`，C 里改成文件级 static +
//    `box_crc_` 前缀的导出函数。
//
// C: `using ReadFn = ssize_t (*)(int, void *, size_t);` 一类别名换成 typedef。

typedef ssize_t (*ReadFn)(int, void *, size_t);
typedef int (*CloseFn)(int);
typedef ssize_t (*ReadvFn)(int, const struct iovec *, int);
typedef ssize_t (*Pread64Fn)(int, void *, size_t, off64_t);
typedef ssize_t (*PreadFn)(int, void *, size_t, off_t);
typedef ssize_t (*PreadvFn)(int, const struct iovec *, int, off_t);
typedef ssize_t (*Preadv64Fn)(int, const struct iovec *, int, off64_t);
typedef ssize_t (*ProcessVmReadvFn)(pid_t, const struct iovec *, unsigned long,
                                    const struct iovec *, unsigned long, unsigned long);
typedef long (*PtraceFn)(int, pid_t, void *, void *);

// C: 旧的 `Hook::Slot g_read;` 等是带默认构造的全局对象；C 里用 BOX_HOOK_SLOT_INIT
//    显式零初始化（等价于旧实现的“原子指针为 NULL”）。
static box_hook_slot_t g_read = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_close = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_readv = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_pread64 = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_pread = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_preadv = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_preadv64 = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_process_vm_readv = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_ptrace = BOX_HOOK_SLOT_INIT;

static _Atomic bool g_installed;

static size_t install_one(box_hook_installer_t *installer, const char *symbol,
                          dobby_dummy_func_t replacement, box_hook_slot_t *slot) {
    return box_hook_installer_hook(installer, symbol, replacement, slot, false) ? 1 : 0;
}

// 是否每个模块都已经建立镜像容器。
//
// 只有没有容器的模块才需要内存侧伪装：sanitize_memory 对 image_container_active() 的
// 模块一律跳过（两个方向的伪装必须讲同一个故事，见 crc_image.c 的说明）。因此当所有
// 模块的容器都就绪时，下面这一整套 libc inline hook 不会改变任何一次读取的结果，却会在
// libc 的可执行段里留下 12/16 字节的入口补丁——那正是检测方「可执行段被改写」能抓到的
// 东西。宁可不装。
//
// 判定前先补一次 ensure_image_container：容器可能在更早的 preload 阶段因为拿不到可写
// 目录而失败，等应用自己的 so 进了 maps、包名目录能从 maps 反推出来之后就能建成。
static bool every_module_has_container(void) {
    size_t count = box_crc_image_module_count();
    if (count == 0) {
        return false;
    }
    bool all_ready = true;
    for (size_t i = 0; i < count; ++i) {
        if (box_crc_image_container_active(i)) {
            continue;
        }
        box_crc_ensure_image_container(i);
        if (!box_crc_image_container_active(i)) {
            all_ready = false;
        }
    }
    return all_ready;
}

// /proc/<pid>/mem 的 fd 识别。
//
// 判定的顺序刻意做成“先看地址、再看 fd”：
//   - 读到的地址（read 用当前偏移倒推、pread 用显式偏移）不在任何镜像区间里时，连 fd
//     都不用看，直接返回。普通文件的读取走的就是这条路径，热路径上没有任何额外系统调用；
//   - 只有地址正好落在某个模块只读段里（检测方读 /proc/self/mem 的典型形态），才确认这个
//     fd 是不是本进程的 mem fd。
//
// 这样既避免了“每个普通文件 fd 都要 readlink 一次”的性能灾难，也不会因为 fd 号复用而
// 漏判：命中区间时若缓存说“不是 mem”，会重新 readlink 确认一次。
//
// 这里所有路径都用裸系统调用：io 模块 hook 了 readlinkat/open 等路径函数，走 libc 会被
// 重定向，导致判断错误。
//
// C: 旧的 `enum FdState : uint8_t {...}` 带底层类型；C 的 enum 底层类型由实现决定，
//    而我们按 uint8_t 存表（省 3/4 内存），所以改成宏 + uint8_t 常量，存储时不用强转。
#define BOX_CRC_FD_UNKNOWN 0u
#define BOX_CRC_FD_OTHER 1u
#define BOX_CRC_FD_SELF_MEM 2u

#define BOX_CRC_FD_TABLE_SIZE 4096

static _Atomic uint8_t g_fd_state[BOX_CRC_FD_TABLE_SIZE];

static _Atomic pid_t g_self_pid;

static pid_t self_pid(void) {
    pid_t pid = atomic_load_explicit(&g_self_pid, memory_order_relaxed);
    if (pid == 0) {
        pid = (pid_t)syscall(__NR_getpid);
        atomic_store_explicit(&g_self_pid, pid, memory_order_relaxed);
    }
    return pid;
}

// path 形如 /proc/<pid>/mem、/proc/self/mem、/proc/thread-self/mem、
// /proc/<pid>/task/<tid>/mem。只接受 pid 等于本进程的写法。
static bool path_is_self_mem(const char *path) {
    static const char g_proc_prefix[] = "/proc/";
    if (path == NULL || strncmp(path, g_proc_prefix, sizeof(g_proc_prefix) - 1) != 0) {
        return false;
    }
    const char *tail = strrchr(path, '/');
    if (tail == NULL || strcmp(tail, "/mem") != 0) {
        return false;
    }
    const char *cursor = path + sizeof(g_proc_prefix) - 1;
    if (strncmp(cursor, "self/", 5) == 0) {
        return true;
    }
    if (strncmp(cursor, "thread-self/", 12) == 0) {
        return true;
    }
    char *end = NULL;
    long pid = strtol(cursor, &end, 10);
    if (end == cursor) {
        return false;
    }
    return pid == (long)self_pid();
}

static bool classify_fd(int fd) {
    if (fd < 0) {
        return false;
    }
    char link[64];
    int written = snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    if (written <= 0 || (size_t)written >= sizeof(link)) {
        return false;
    }
    char target[256];
    long n = syscall(__NR_readlinkat, AT_FDCWD, link, target, sizeof(target) - 1);
    if (n <= 0 || (size_t)n >= sizeof(target)) {
        return false;
    }
    target[n] = '\0';
    return path_is_self_mem(target);
}

// 只在“地址已经命中镜像区间”时调用，因此这里可以放心地做一次 readlink。
static bool confirm_self_mem_fd(int fd) {
    if (fd < 0) {
        return false;
    }
    if (fd < BOX_CRC_FD_TABLE_SIZE &&
        atomic_load_explicit(&g_fd_state[fd], memory_order_relaxed) == BOX_CRC_FD_SELF_MEM) {
        return true;
    }
    bool mem = classify_fd(fd);
    if (fd < BOX_CRC_FD_TABLE_SIZE) {
        atomic_store_explicit(&g_fd_state[fd], (uint8_t)(mem ? BOX_CRC_FD_SELF_MEM : BOX_CRC_FD_OTHER),
                              memory_order_relaxed);
    }
    return mem;
}

// close 时失效分类缓存，防止 fd 号复用后把普通 fd 当成 /proc/<pid>/mem。
static void on_fd_close(int fd) {
    if (fd < 0 || fd >= BOX_CRC_FD_TABLE_SIZE) {
        return;
    }
    atomic_store_explicit(&g_fd_state[fd], (uint8_t)BOX_CRC_FD_UNKNOWN, memory_order_relaxed);
}

// 地址命中镜像区间之后，再确认这个 fd 确实是本进程的 mem fd。
static bool read_targets_image(int fd, size_t length, uintptr_t address) {
    if (!box_crc_touches_image(address, length)) {
        return false;
    }
    return confirm_self_mem_fd(fd);
}

// 已排好序的 iovec 链：从 address 开始，把前 length 个字节依序映射到各 iov。
static void sanitize_local_iovecs(const struct iovec *iov, int iovcnt, uintptr_t address,
                                  size_t length) {
    size_t remaining = length;
    uintptr_t cursor = address;
    for (int i = 0; i < iovcnt && remaining > 0; ++i) {
        if (iov[i].iov_base == NULL || iov[i].iov_len == 0) {
            continue;
        }
        size_t chunk = remaining;
        if (chunk > (size_t)iov[i].iov_len) {
            chunk = (size_t)iov[i].iov_len;
        }
        box_crc_sanitize_memory(cursor, iov[i].iov_base, chunk);
        cursor += chunk;
        remaining -= chunk;
    }
}

// read()/readv() 之后：用当前文件偏移倒推出这次读取的起始地址。
static void sanitize_current_offset(int fd, void *buffer, size_t length) {
    long long position = (long long)syscall(__NR_lseek, fd, 0, SEEK_CUR);
    if (position < 0 || (unsigned long long)position < length) {
        return;
    }
    uintptr_t address = (uintptr_t)(position - (long long)length);
    if (!read_targets_image(fd, length, address)) {
        return;
    }
    box_crc_sanitize_memory(address, buffer, length);
}

// 只在 hide 模块的 read hook 不存在时安装（正常情况下 crc 通过 read sink 复用 map_hider
// 的 hook，避免对同一地址二次 DobbyHook）。
static ssize_t hooked_read(int fd, void *buffer, size_t count) {
    // C: `reinterpret_cast<ReadFn>(Hook::slot_get(g_read))` 换成显式转换。
    ReadFn real = (ReadFn)box_hook_slot_get(&g_read);
    ssize_t n = real != NULL ? real(fd, buffer, count)
                             : (ssize_t)syscall(__NR_read, fd, buffer, count);
    if (n > 0) {
        sanitize_current_offset(fd, buffer, (size_t)n);
    }
    return n;
}

static ssize_t hooked_readv(int fd, const struct iovec *iov, int iovcnt) {
    ReadvFn real = (ReadvFn)box_hook_slot_get(&g_readv);
    ssize_t n = real != NULL ? real(fd, iov, iovcnt)
                             : (ssize_t)syscall(__NR_readv, fd, iov, iovcnt);
    if (n <= 0 || iov == NULL || iovcnt <= 0) {
        return n;
    }
    long long position = (long long)syscall(__NR_lseek, fd, 0, SEEK_CUR);
    if (position < 0 || (unsigned long long)position < (size_t)n) {
        return n;
    }
    uintptr_t address = (uintptr_t)(position - (long long)n);
    if (!read_targets_image(fd, (size_t)n, address)) {
        return n;
    }
    sanitize_local_iovecs(iov, iovcnt, address, (size_t)n);
    return n;
}

static int hooked_close(int fd) {
    CloseFn real = (CloseFn)box_hook_slot_get(&g_close);
    on_fd_close(fd);
    // 见 common/syscall_util.c 的 fdsan 说明：libc 的 close() 以 expected_tag=0 检查
    // 属主表，陈旧的属主 tag 会让它当场 abort，先清成 unowned 再关。
    sys_fd_forget_owner(fd);
    // libc 的 close() 自身会走 android_fdsan_close_with_tag，但 trampoline 尚未发布时
    // 只能自己降级 —— 这条降级路径同样必须清 fdsan 属主表，不能裸 syscall。
    return real != NULL ? real(fd) : sys_close(fd);
}

// hide 模块在非 maps fd 读完后回调这里。fd 偏移已经前进了 length。
static void on_read_sink(int fd, void *buffer, size_t length) {
    if (!atomic_load_explicit(&g_installed, memory_order_acquire) || length == 0) {
        return;
    }
    sanitize_current_offset(fd, buffer, length);
}

static ssize_t hooked_pread64(int fd, void *buffer, size_t count, off64_t offset) {
    Pread64Fn real = (Pread64Fn)box_hook_slot_get(&g_pread64);
    ssize_t n = real != NULL ? real(fd, buffer, count, offset)
                             : (ssize_t)syscall(__NR_pread64, fd, buffer, count, offset);
    if (n > 0 && offset >= 0 &&
        read_targets_image(fd, (size_t)n, (uintptr_t)offset)) {
        box_crc_sanitize_memory((uintptr_t)offset, buffer, (size_t)n);
    }
    return n;
}

static ssize_t hooked_pread(int fd, void *buffer, size_t count, off_t offset) {
    PreadFn real = (PreadFn)box_hook_slot_get(&g_pread);
    ssize_t n = real != NULL ? real(fd, buffer, count, offset)
                             : (ssize_t)syscall(__NR_pread64, fd, buffer, count, offset);
    uintptr_t address = (uintptr_t)((uint64_t)offset);
    if (n > 0 && offset >= 0 && read_targets_image(fd, (size_t)n, address)) {
        box_crc_sanitize_memory(address, buffer, (size_t)n);
    }
    return n;
}

static ssize_t hooked_preadv64(int fd, const struct iovec *iov, int iovcnt, off64_t offset) {
    Preadv64Fn real = (Preadv64Fn)box_hook_slot_get(&g_preadv64);
    ssize_t n = real != NULL ? real(fd, iov, iovcnt, offset)
                             : (ssize_t)syscall(__NR_preadv, fd, iov, iovcnt, offset);
    uintptr_t address = (uintptr_t)offset;
    if (n > 0 && offset >= 0 && iov != NULL && iovcnt > 0 &&
        read_targets_image(fd, (size_t)n, address)) {
        sanitize_local_iovecs(iov, iovcnt, address, (size_t)n);
    }
    return n;
}

static ssize_t hooked_preadv(int fd, const struct iovec *iov, int iovcnt, off_t offset) {
    PreadvFn real = (PreadvFn)box_hook_slot_get(&g_preadv);
    ssize_t n = real != NULL ? real(fd, iov, iovcnt, offset)
                             : (ssize_t)syscall(__NR_preadv, fd, iov, iovcnt, offset);
    uintptr_t address = (uintptr_t)((uint64_t)offset);
    if (n > 0 && offset >= 0 && iov != NULL && iovcnt > 0 &&
        read_targets_image(fd, (size_t)n, address)) {
        sanitize_local_iovecs(iov, iovcnt, address, (size_t)n);
    }
    return n;
}

static ssize_t hooked_process_vm_readv(pid_t pid, const struct iovec *local,
                                       unsigned long local_count, const struct iovec *remote,
                                       unsigned long remote_count, unsigned long flags) {
    ProcessVmReadvFn real = (ProcessVmReadvFn)box_hook_slot_get(&g_process_vm_readv);
    ssize_t n = real != NULL
                        ? real(pid, local, local_count, remote, remote_count, flags)
                        : (ssize_t)syscall(__NR_process_vm_readv, pid, local, local_count,
                                           remote, remote_count, flags);
    if (n <= 0 || pid != self_pid() || local == NULL || remote == NULL) {
        return n;
    }

    // kernel 按 iovec 顺序把 remote 的第 i 段拷到 local 的对应位置；这里按同样的顺序重建
    // (remote 地址, local 地址) 对，只处理实际返回的 n 字节。
    size_t remaining = (size_t)n;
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
        if (local[li].iov_base == NULL || remote[ri].iov_base == NULL) {
            break;
        }
        size_t chunk = remaining;
        const size_t local_left = (size_t)local[li].iov_len - local_offset;
        const size_t remote_left = (size_t)remote[ri].iov_len - remote_offset;
        if (chunk > local_left) {
            chunk = local_left;
        }
        if (chunk > remote_left) {
            chunk = remote_left;
        }
        if (chunk == 0) {
            break;
        }
        uint8_t *destination = (uint8_t *)local[li].iov_base + local_offset;
        uintptr_t source = (uintptr_t)remote[ri].iov_base + remote_offset;
        box_crc_sanitize_memory(source, destination, chunk);
        local_offset += chunk;
        remote_offset += chunk;
        remaining -= chunk;
    }
    return n;
}

static long hooked_ptrace(int request, pid_t pid, void *address, void *data) {
    PtraceFn real = (PtraceFn)box_hook_slot_get(&g_ptrace);
    long result = real != NULL ? real(request, pid, address, data)
                               : (long)syscall(__NR_ptrace, request, pid, address, data);
    if (data == NULL || pid != self_pid()) {
        return result;
    }
    if (request != PTRACE_PEEKDATA && request != PTRACE_PEEKTEXT) {
        return result;
    }
    // bionic 的 ptrace() 包装成功时返回 0，并把读到的字写进 *data；失败返回 -1。只在明确
    // 的成功路径上改写，避免踩到未初始化的字。
    if (result != 0) {
        return result;
    }
    long word = 0;
    memcpy(&word, data, sizeof(word));
    box_crc_sanitize_memory((uintptr_t)address, &word, sizeof(word));
    memcpy(data, &word, sizeof(word));
    return result;
}

void box_crc_install_memory_hooks(void) {
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        return;
    }
    if (box_crc_image_range_count() == 0) {
        LOGW("crc: no disk image ranges, memory hooks are not installed");
        return;
    }

    // 所有模块的镜像容器都已就绪时，这一层对任何一次读取都不产生效果：容器就绪的模块会
    // 被 sanitize_memory 整个跳过（内存侧必须保持活内存）。装了也只是白装，代价却是在
    // libc 的可执行段里留下 read / pread / pread64 / preadv / preadv64 / readv 的函数
    // 入口补丁——检测方按 maps 区间逐段做 CRC 时，那些补丁本身就构成「可执行段被改写」。
    //
    // 磁盘侧的镜像才是讲这个故事的正确位置（内容就是活内存），内存侧不需要参与。只有确实
    // 存在「容器建不起来」的模块时才需要这层兜底：那时磁盘侧没法伪装，只能退而把读到的
    // 内存换成磁盘字节，两边才一致。
    if (every_module_has_container()) {
        LOGI("crc: every module has an image container, memory-read hooks are not needed");
        return;
    }

    // C: 旧的 `Hook::Installer installer("libc.so");`（构造函数即 init、析构即 close）
    //    换成显式 init。box_hook_installer_close 是空函数（不 dlclose），但旧实现的对
    //    象是栈对象、离开作用域就调 close，这里在单出口处补上同样的调用。
    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (!box_hook_installer_valid(&installer)) {
        LOGE("crc: libc hook installer unavailable");
        box_hook_installer_close(&installer);
        return;
    }

    size_t installed = 0;
    installed += install_one(&installer, "pread64", (dobby_dummy_func_t)&hooked_pread64,
                             &g_pread64);
    installed += install_one(&installer, "pread", (dobby_dummy_func_t)&hooked_pread,
                             &g_pread);
    installed += install_one(&installer, "preadv64", (dobby_dummy_func_t)&hooked_preadv64,
                             &g_preadv64);
    installed += install_one(&installer, "preadv", (dobby_dummy_func_t)&hooked_preadv,
                             &g_preadv);
    installed += install_one(&installer, "readv", (dobby_dummy_func_t)&hooked_readv,
                             &g_readv);
    installed += install_one(&installer, "process_vm_readv",
                             (dobby_dummy_func_t)&hooked_process_vm_readv,
                             &g_process_vm_readv);
    installed += install_one(&installer, "ptrace", (dobby_dummy_func_t)&hooked_ptrace,
                             &g_ptrace);

    // read(/proc/self/mem) 走 hide 模块已有的 read hook：它把“不是 maps 的读取”原样透传，
    // 我们只需要在透传完成后看一眼缓冲区。若 hide 模块没有装上 read hook，再退回自己
    // hook read。
    if (box_hide_has_map_read_hook()) {
        box_hide_set_read_sink(&on_read_sink);
        LOGD("crc: attached read sink to hide map_hider");
    } else {
        installed += install_one(&installer, "read", (dobby_dummy_func_t)&hooked_read,
                                 &g_read);
        LOGW("crc: hide map_hider read hook missing, installed own read hook");
    }

    // fd 分类缓存的失效依赖 close hook。
    if (box_hide_has_fd_close_hook()) {
        box_hide_set_fd_close_sink(&on_fd_close);
    } else {
        installed += install_one(&installer, "close", (dobby_dummy_func_t)&hooked_close,
                                 &g_close);
        LOGW("crc: hide map_hider close hook missing, installed own close hook");
    }

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("crc: %zu memory-read hook(s) installed", installed);
    box_hook_installer_close(&installer);
}

bool box_crc_memory_hooks_installed(void) {
    return atomic_load_explicit(&g_installed, memory_order_acquire);
}
