#include <pthread.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <time.h>
#include <stdlib.h>
#include <unistd.h>

#include "config/config.h"
#include "exec/exec.h"
#include "hide/hide.h"
#include "hook/hook.h"
#include "io/io.h"
#include "link/link.h"
#include "log.h"
#include "preload.h"
#include "syscall/syscall.h"
#include "vm_vpid.h"

// 预加载初始化入口。
//
// 模块只在下面 box_preload_run() 里按固定顺序直接调用各自的初始化函数，不再维护
// 名字 / 回调 / 优先级组成的注册表：模块集合是编译期固定的五个，注册表带来的动态
// 分配、排序、加锁全是白付的开销。执行顺序就是代码顺序，改顺序改代码即可。
//
// 顺序约束（仅在需要"为什么是这个顺序"时读）：
//   link    必须最先，且内部阻塞到 clientconfig 下发 —— 其余模块都依赖它的配置；
//   hide    次之，提供后续模块复用的 hide/read hook 基础；
//   io      再次，安装文件重定向 hook；
//   exec    紧随 io：execve 的 hook 独立于 io 的表，但它读 io 的重定向快照、
//           并在 io 已装好其它 hook 的调用布局上工作；
//   syscall 最后，在已有的 hook 布局之上安装系统调用层拦截。
// crc 刻意不在此列：它从未被启用过（box_crc_preload_init 没有调用点），要启用是
// 独立的行为变更，不是这里的重排。

// 幂等用一把只保护"是否已执行"标志的锁，而不是 pthread_once：本库会被 LD_PRELOAD 进
// 会 fork 的访客进程，fork 恰好落在初始化途中时 pthread_once 的子进程会永久卡在
// in-progress 状态；这里锁只在翻转标志的瞬间持有，回调在锁外跑（与旧实现一致）。
static pthread_mutex_t g_run_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool g_has_run = false;

struct box_sigbus_guard_kernel_action {
    uintptr_t handler;
    unsigned long flags;
    uintptr_t restorer;
    unsigned long mask;
};

#define BOX_SIGBUS_GUARD_MAX_LISTENERS 128

static uintptr_t g_sigbus_guard_initial_handler = 0;
static _Atomic unsigned g_sigbus_guard_logs = 0;
static _Atomic int g_sigbus_guard_listeners[BOX_SIGBUS_GUARD_MAX_LISTENERS];
static _Atomic int g_sigbus_guard_listener_count = 0;
static _Atomic int g_sigbus_guard_propagated = 0;
static _Atomic int g_sigbus_guard_propagated_ok = 0;
static _Atomic int g_sigbus_guard_failed_count = 0;
static _Atomic int g_sigbus_guard_failed_tids[16];
static struct sock_filter g_sigbus_guard_filter[8];
static struct sock_fprog g_sigbus_guard_program;

static void box_sigbus_guard_add_listener(int fd) {
    const int index = atomic_fetch_add(&g_sigbus_guard_listener_count, 1);
    if (index < BOX_SIGBUS_GUARD_MAX_LISTENERS) {
        atomic_store(&g_sigbus_guard_listeners[index], fd);
    } else {
        syscall(SYS_close, fd);
    }
}

static bool box_sigbus_guard_read_user(int pid, void *destination, size_t length,
                                       uintptr_t source) {
    struct iovec local;
    struct iovec remote;
    local.iov_base = destination;
    local.iov_len = length;
    remote.iov_base = (void *) source;
    remote.iov_len = length;
    const long copied = syscall(SYS_process_vm_readv, pid,
                                &local, 1, &remote, 1, 0);
    return copied == (long) length;
}

static int box_sigbus_guard_tgid_of(int tid) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/status", tid);
    const int fd = (int) syscall(SYS_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return -1;
    }
    char buffer[2048];
    const long count = syscall(SYS_read, fd, buffer, sizeof(buffer) - 1);
    syscall(SYS_close, fd);
    if (count <= 0) {
        return -1;
    }
    buffer[count] = '\0';
    const char *line = strstr(buffer, "Tgid:");
    if (line == NULL) {
        return -1;
    }
    return (int) strtol(line + 5, NULL, 10);
}

// 返回地址所在的映射；只有可执行映射才算合法 handler。
static bool box_sigbus_guard_mapping_of(int tgid, uintptr_t address, char *path,
                                        size_t path_size, bool *executable) {
    char maps_path[64];
    if (tgid <= 0) {
        tgid = (int) syscall(SYS_getpid);
    }
    snprintf(maps_path, sizeof(maps_path), "/proc/%d/maps", tgid);
    const int fd = (int) syscall(SYS_openat, AT_FDCWD, maps_path,
                                 O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    char chunk[8192];
    char line[1024];
    size_t line_len = 0;
    bool found = false;
    path[0] = '\0';
    *executable = false;
    for (;;) {
        const long count = syscall(SYS_read, fd, chunk, sizeof(chunk));
        if (count <= 0) {
            break;
        }
        for (long i = 0; i < count; i++) {
            const char c = chunk[i];
            if (c == '\n') {
                line[line_len] = '\0';
                unsigned long start = 0;
                unsigned long finish = 0;
                char permissions[8] = {0};
                if (sscanf(line, "%lx-%lx %7s", &start, &finish, permissions) == 3 &&
                    address >= (uintptr_t) start && address < (uintptr_t) finish) {
                    *executable = permissions[2] == 'x';
                    const char *slash = strchr(line, '/');
                    if (slash != NULL) {
                        strncpy(path, slash, path_size - 1);
                        path[path_size - 1] = '\0';
                    }
                    found = true;
                    break;
                }
                line_len = 0;
            } else if (line_len + 1 < sizeof(line)) {
                line[line_len++] = c;
            }
        }
        if (found) {
            break;
        }
    }
    syscall(SYS_close, fd);
    return found;
}

// 只允许真正的 crash handler：对齐、落在可执行映射内；libc 里除初始/首次
// debuggerd handler 外一律拒绝（libanogs 的未初始化值多次落成 libc 中间地址）；
// 本框架 vmpreload/vmcore 里的陈旧返回地址也拒绝。
static bool box_sigbus_guard_is_fatal_signal(int signal_number) {
    return signal_number == SIGSEGV || signal_number == SIGBUS ||
           signal_number == SIGILL || signal_number == SIGFPE ||
           signal_number == SIGABRT || signal_number == SIGTRAP;
}

static bool box_sigbus_guard_handler_allowed(int signal_number, int tgid,
                                             bool same_process, uintptr_t handler,
                                             unsigned long flags, char *path,
                                             size_t path_size) {
    if (handler == (uintptr_t) SIG_DFL || handler == (uintptr_t) SIG_IGN) {
        return true;
    }
    // 致命信号的合法 crash handler 都是 sigaction+SA_SIGINFO；libanogs 未初始化的
    // struct sigaction 实测 flags=0（有些还恰好对齐到 base.apk 内的陈旧返回值）。
    if (box_sigbus_guard_is_fatal_signal(signal_number) &&
        (flags & SA_SIGINFO) == 0) {
        return false;
    }
    if (handler < 0x1000 || (handler & 3U) != 0) {
        return false;
    }
    bool executable = false;
    if (!box_sigbus_guard_mapping_of(tgid, handler, path, path_size, &executable) ||
        !executable) {
        return false;
    }
    if (strstr(path, "libvmpreload.so") != NULL || strstr(path, "libvmcore.so") != NULL) {
        return false;
    }
    (void) same_process;
    return true;
}

static void *box_sigbus_guard_worker(void *argument) {
    const int listener = (int) (intptr_t) argument;
    for (;;) {
        struct seccomp_notif probe;
        memset(&probe, 0, sizeof(probe));
        // 阻塞等待：每个 listener 独立 worker，避免 poll/非阻塞兼容问题。
        if (ioctl(listener, SECCOMP_IOCTL_NOTIF_RECV, &probe) != 0) {
            if (errno == EINTR) {
                continue;
            }
            return NULL;
        }
        // 已取出 notification，直接处理（probe 就是 request）。
        const uintptr_t act = (uintptr_t) probe.data.args[1];
        const uintptr_t oldact = (uintptr_t) probe.data.args[2];
        const int signal_number = (int) probe.data.args[0];
        const uintptr_t caller = (uintptr_t) probe.data.instruction_pointer;
        const int tgid = box_sigbus_guard_tgid_of((int) probe.pid);
        const bool same_process = tgid == (int) syscall(SYS_getpid);
        struct box_sigbus_guard_kernel_action raw_action;
        memset(&raw_action, 0, sizeof(raw_action));
        const bool have_action =
                act != 0 && box_sigbus_guard_read_user(
                                  tgid > 0 ? tgid : (int) syscall(SYS_getpid),
                                  &raw_action, sizeof(raw_action), act);
        char path[256];
        const bool allowed =
                (!same_process && !have_action) ||
                (have_action &&
                 box_sigbus_guard_handler_allowed(signal_number, tgid, same_process,
                                                  raw_action.handler, raw_action.flags,
                                                  path, sizeof(path)));
        const unsigned log_index = atomic_fetch_add(&g_sigbus_guard_logs, 1);
        if (!allowed) {
            if (log_index < 128) {
                LOGW("sigbus guard: blocked invalid signal=%d handler=%p flags=%lx "
                     "caller=%p act=%p old=%p tid=%u tgid=%d",
                     signal_number,
                     have_action ? (void *) raw_action.handler : NULL,
                     have_action ? raw_action.flags : 0UL,
                     (void *) caller, (void *) act, (void *) oldact,
                     (unsigned) probe.pid, tgid);
            }
        } else if (log_index < 128) {
            LOGI("sigbus guard: allow signal=%d handler=%p flags=%lx path=%s "
                 "caller=%p tid=%u tgid=%d",
                 signal_number,
                 (void *) raw_action.handler, raw_action.flags,
                 path[0] != '\0' ? path : "SIG_DFL/SIG_IGN",
                 (void *) caller, (unsigned) probe.pid, tgid);
        }

        struct seccomp_notif_resp response;
        memset(&response, 0, sizeof(response));
        response.id = probe.id;
        if (allowed) {
            response.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
        } else {
            response.error = 0;
            response.val = 0;
        }
        if (ioctl(listener, SECCOMP_IOCTL_NOTIF_SEND, &response) != 0 &&
            errno != ENOENT) {
            LOGW("sigbus guard: NOTIF_SEND failed errno=%d", errno);
        }
    }
}

static void *box_sigbus_guard_manager(void *argument) {
    (void) argument;
    int next = 0;
    for (;;) {
        int count = atomic_load(&g_sigbus_guard_listener_count);
        if (count > BOX_SIGBUS_GUARD_MAX_LISTENERS) {
            count = BOX_SIGBUS_GUARD_MAX_LISTENERS;
        }
        while (next < count) {
            const int fd = atomic_load(&g_sigbus_guard_listeners[next]);
            if (fd < 0) {
                break;
            }
            pthread_t worker;
            pthread_attr_t attributes;
            pthread_attr_init(&attributes);
            pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
            pthread_attr_setstacksize(&attributes, 64 * 1024);
            if (pthread_create(&worker, &attributes, box_sigbus_guard_worker,
                               (void *) (intptr_t) fd) != 0) {
                LOGW("sigbus guard: worker create failed errno=%d", errno);
                syscall(SYS_close, fd);
            }
            pthread_attr_destroy(&attributes);
            next++;
        }
        struct timespec delay;
        delay.tv_sec = 0;
        delay.tv_nsec = 5 * 1000 * 1000;
        nanosleep(&delay, NULL);
    }
    return NULL;
}

static void box_sigbus_guard_signal_handler(int signal_number, siginfo_t *info,
                                            void *context) {
    (void) signal_number;
    (void) info;
    (void) context;
    bool ok = false;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0) {
        const long listener = syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER,
                                      SECCOMP_FILTER_FLAG_NEW_LISTENER,
                                      &g_sigbus_guard_program);
        if (listener >= 0) {
            box_sigbus_guard_add_listener((int) listener);
            ok = true;
        }
    }
    if (ok) {
        atomic_fetch_add(&g_sigbus_guard_propagated_ok, 1);
    } else {
        const int index = atomic_fetch_add(&g_sigbus_guard_failed_count, 1);
        if (index < 16) {
            atomic_store(&g_sigbus_guard_failed_tids[index],
                         (int) syscall(SYS_gettid));
        }
    }
    atomic_fetch_add(&g_sigbus_guard_propagated, 1);
}

static int box_sigbus_guard_collect_tids(int *tids, int capacity) {
    DIR *directory = opendir("/proc/self/task");
    if (directory == NULL) {
        return 0;
    }
    const int self = (int) syscall(SYS_gettid);
    int count = 0;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        if (entry->d_name[0] < '0' || entry->d_name[0] > '9') {
            continue;
        }
        char *end = NULL;
        const long tid = strtol(entry->d_name, &end, 10);
        if (end == entry->d_name || *end != '\0' || tid <= 0 || (int) tid == self) {
            continue;
        }
        if (count < capacity) {
            tids[count++] = (int) tid;
        }
    }
    closedir(directory);
    return count;
}

static void box_sigbus_guard_propagate_to_existing_threads(void) {
    int tids[256];
    const int tid_count = box_sigbus_guard_collect_tids(tids, 256);
    if (tid_count <= 0) {
        LOGI("sigbus guard: no existing threads to propagate");
        return;
    }

    struct sigaction action;
    struct sigaction previous;
    memset(&action, 0, sizeof(action));
    memset(&previous, 0, sizeof(previous));
    action.sa_sigaction = box_sigbus_guard_signal_handler;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGURG, &action, &previous) != 0) {
        LOGW("sigbus guard: sigaction(SIGURG) failed errno=%d", errno);
        return;
    }

    atomic_store(&g_sigbus_guard_propagated, 0);
    atomic_store(&g_sigbus_guard_propagated_ok, 0);
    atomic_store(&g_sigbus_guard_failed_count, 0);
    const int pid = (int) syscall(SYS_getpid);
    for (int i = 0; i < tid_count; i++) {
        syscall(SYS_tgkill, pid, tids[i], SIGURG);
    }
    int delivered = 0;
    for (int wait = 0; wait < 300; wait++) {
        delivered = atomic_load(&g_sigbus_guard_propagated);
        if (delivered >= tid_count) {
            break;
        }
        struct timespec delay;
        delay.tv_sec = 0;
        delay.tv_nsec = 1000 * 1000;
        nanosleep(&delay, NULL);
    }
    sigaction(SIGURG, &previous, NULL);
    const int ok_count = atomic_load(&g_sigbus_guard_propagated_ok);
    const int failed_count = atomic_load(&g_sigbus_guard_failed_count);
    LOGI("sigbus guard: propagated to %d/%d existing threads, installed=%d failed=%d",
         delivered, tid_count, ok_count, failed_count);
    for (int i = 0; i < failed_count && i < 16; i++) {
        LOGW("sigbus guard: propagation failed tid=%d",
             atomic_load(&g_sigbus_guard_failed_tids[i]));
    }
}

static void box_sigbus_guard_install(void) {
    static bool installed = false;
    if (installed) {
        return;
    }
    installed = true;

    for (int i = 0; i < BOX_SIGBUS_GUARD_MAX_LISTENERS; i++) {
        atomic_store(&g_sigbus_guard_listeners[i], -1);
    }

    struct box_sigbus_guard_kernel_action initial;
    memset(&initial, 0, sizeof(initial));
    if (syscall(SYS_rt_sigaction, SIGBUS, NULL, &initial,
                (long) sizeof(unsigned long)) == 0) {
        g_sigbus_guard_initial_handler = initial.handler;
    }
    LOGI("sigbus guard: initial SIGBUS handler=%p flags=%lx",
         (void *) g_sigbus_guard_initial_handler, initial.flags);

    // 只捕获标准信号（1..31）的 handler 安装；act==NULL 的查询与实时信号直接放行。
    // 实时信号（如 33）会被 ART/WebView/驱动在热路径上反复 rt_sigaction，走 USER_NOTIF
    // 会把目标线程同步挂到单 worker 上（每个线程每帧被阻塞并打日志），既拖慢渲染也
    // 放大 Surface/BufferQueue 与 binder 的竞态；而 libanogs 的垃圾 handler 全在标准
    // 致命信号 4/5/6/7/11 上，无需拦截实时信号。
    g_sigbus_guard_filter[0] = (struct sock_filter)
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr));
    g_sigbus_guard_filter[1] = (struct sock_filter)
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, __NR_rt_sigaction, 0, 5);
    g_sigbus_guard_filter[2] = (struct sock_filter)
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[0]));
    g_sigbus_guard_filter[3] = (struct sock_filter)
            BPF_JUMP(BPF_JMP | BPF_JGT | BPF_K, 31, 3, 0);
    g_sigbus_guard_filter[4] = (struct sock_filter)
            BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, args[1]));
    g_sigbus_guard_filter[5] = (struct sock_filter)
            BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0, 1, 0);
    g_sigbus_guard_filter[6] = (struct sock_filter)
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_USER_NOTIF);
    g_sigbus_guard_filter[7] = (struct sock_filter)
            BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    g_sigbus_guard_program.len = 8;
    g_sigbus_guard_program.filter = g_sigbus_guard_filter;

    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) {
        LOGW("sigbus guard: PR_SET_NO_NEW_PRIVS failed errno=%d", errno);
        return;
    }

    // 5.10 内核要求 TSYNC 与 NEW_LISTENER 同用时显式带上 TSYNC_ESRCH；成功时
    // 一次性把所有已存在线程同步到同一个 listener，没有逐线程窗口。个别线程已有
    // 分叉的 seccomp 过滤器时 TSYNC 会失败（-ESRCH），再退回逐线程 SIGURG 安装。
    long listener = syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER,
                            SECCOMP_FILTER_FLAG_NEW_LISTENER |
                                    SECCOMP_FILTER_FLAG_TSYNC |
                                    SECCOMP_FILTER_FLAG_TSYNC_ESRCH,
                            &g_sigbus_guard_program);
    const bool synced = listener >= 0;
    if (!synced) {
        const int sync_error = errno;
        LOGW("sigbus guard: TSYNC listener ret=%ld errno=%d; fallback per-thread",
             listener, sync_error);
        listener = syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER,
                           SECCOMP_FILTER_FLAG_NEW_LISTENER,
                           &g_sigbus_guard_program);
    }
    if (listener < 0) {
        LOGW("sigbus guard: seccomp user-notif listener install failed errno=%d", errno);
        return;
    }
    box_sigbus_guard_add_listener((int) listener);

    pthread_t manager;
    pthread_attr_t attributes;
    pthread_attr_init(&attributes);
    pthread_attr_setdetachstate(&attributes, PTHREAD_CREATE_DETACHED);
    pthread_attr_setstacksize(&attributes, 64 * 1024);
    const bool manager_ok =
            pthread_create(&manager, &attributes, box_sigbus_guard_manager, NULL) == 0;
    if (!manager_ok) {
        LOGW("sigbus guard: manager thread create failed errno=%d", errno);
    }
    pthread_attr_destroy(&attributes);

    if (manager_ok) {
        struct box_sigbus_guard_kernel_action bad;
        memset(&bad, 0, sizeof(bad));
        bad.handler = 0x1000;
        bad.flags = 0;
        const long block_result = syscall(SYS_rt_sigaction, SIGBUS, &bad, NULL,
                                          (long) sizeof(unsigned long));
        struct box_sigbus_guard_kernel_action current;
        memset(&current, 0, sizeof(current));
        syscall(SYS_rt_sigaction, SIGBUS, NULL, &current,
                (long) sizeof(unsigned long));
        LOGI("sigbus guard: self-test blocked result=%ld current handler=%p flags=%lx "
             "(initial=%p)",
             block_result, (void *) current.handler, current.flags,
             (void *) g_sigbus_guard_initial_handler);
        if (current.handler != g_sigbus_guard_initial_handler) {
            syscall(SYS_rt_sigaction, SIGBUS, &initial, NULL,
                    (long) sizeof(unsigned long));
        }
    }

    if (synced) {
        LOGI("sigbus guard: user-notif filter installed TSYNC (listener=%d)",
             (int) listener);
    } else {
        box_sigbus_guard_propagate_to_existing_threads();
        LOGI("sigbus guard: user-notif filter installed per-thread (listener=%d)",
             (int) listener);
    }
}

static void run_modules(void) {
    LOGI("preload: initializing modules in pid %d", (int)getpid());

    // box_sigbus_guard_install();

    box_hook_log_config();
    if (!box_hook_prepare()) {
        LOGW("preload: PLT hook backend unavailable; inline backend (%s) only",
             box_hook_inline_backend_name());
    }

    LOGI("preload: initializing module link");
    box_link_preload_init();

    LOGI("preload: initializing module hide");
    // box_hide_preload_init();

    LOGI("preload: initializing module io");
    box_io_preload_init();

    LOGI("preload: initializing module exec");
    box_exec_preload_init();

    LOGI("preload: initializing module syscall");
    box_syscall_preload_init();
}

int box_preload_run(void) {
    pthread_mutex_lock(&g_run_mutex);
    if (g_has_run) {
        pthread_mutex_unlock(&g_run_mutex);
        LOGD("preload: already executed; skip");
        return 0;
    }
    g_has_run = true;
    pthread_mutex_unlock(&g_run_mutex);

    run_modules();
    return BOX_PRELOAD_MODULE_COUNT;
}

// The preload process(client-subprocess) have `BOX_VPID` env variable, but the client-process doesn't
bool box_preload_is_enabled(void) {  // is_client-subprocess
    const char *value = getenv(BOX_PRELOAD_VPID_ENV_NAME);
    if (value == NULL || value[0] == '\0') {
        return false;
    }
    char *end = NULL;
    const long parsed = strtol(value, &end, 10);
    return end != value && parsed >= 0;
}

// ABI：宿主 exec hook 依赖这个符号名把构造函数指过来，改名即失效。
__attribute__((constructor)) void vm_preload_init(void) {
    if (!box_preload_is_enabled()) {
        return;
    }
    box_preload_run();
}
