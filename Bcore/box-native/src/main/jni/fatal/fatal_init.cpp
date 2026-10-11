#include "fatal_init.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <atomic>
#include <new>

#include "../io/hook_slot.h"
#include "../log.h"

// 致命信号诊断：把“进程被哪个信号、在哪条指令、哪个映射打死”写进 logcat。
//
// 为什么要这么绕：
//   - 游戏自带的 ACE 会 prctl(PR_SET_DUMPABLE, 0)，SIGBUS 时既没有 debuggerd
//     tombstone，AMS 的 ApplicationExitInfo 也只有 "SIGNALED 7(SIGBUS)"；
//   - ART 用 libsigchain 接管 sigaction，直接 hook 公开 sigaction 很容易和它的
//     信号链互相递归（链回快照 -> libsigchain 再回调我们）。
//
// 因此这里不 hook sigaction，而是：
//   1. 用 dlsym(libc.so) 拿到**不被 libsigchain 干扰**的 libc sigaction，
//      直接在内核层面把自己装成处理者（绕过信号链）；
//   2. 守卫线程周期性重新确认“内核处理者还是我们”，被 libsigchain / ACE 覆盖后
//      会立刻抢回来；
//   3. 发生信号时先打印现场，再**链回到被我们替换掉的那个处理者**
//      （通常是 libsigchain 的 dispatcher，它会照常走自己的链，行为不变）；
//      没有可链的处理者时才恢复 SIG_DFL 并重抛，让系统照常收尾。
//
// 只在 stub 进程（cmdline 以 ":p<数字>" 结尾）里生效，避免影响宿主主进程。
namespace box::fatal {
namespace {

using SigactionFn = int (*)(int, const struct sigaction *, struct sigaction *);
using PrctlFn = int (*)(int, unsigned long, unsigned long, unsigned long, unsigned long);

constexpr int kWatchSignals[] = {SIGBUS, SIGSEGV, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
constexpr size_t kWatchCount = sizeof(kWatchSignals) / sizeof(kWatchSignals[0]);

// 每个信号最多存这么多份“被替换掉的原始处理者”快照，避免无限增长。
constexpr size_t kMaxSnapshots = 8;

// 每种信号最多打印几次现场，防止坏处理者反复返回导致刷屏。
constexpr unsigned kLogBudget = 8;

// 守卫线程：前 60 秒每 200ms 确认一次，之后每秒一次。
constexpr int kFastTicks = 300;
constexpr long kFastIntervalMs = 200;
constexpr long kSlowIntervalMs = 1000;

struct Snapshot {
    struct sigaction action;
};

std::atomic<Snapshot *> g_chain[kWatchCount];
Snapshot *g_pool[kWatchCount][kMaxSnapshots];
std::atomic<unsigned> g_pool_used[kWatchCount];
std::atomic<unsigned> g_logged[kWatchCount];
std::atomic<bool> g_took_over[kWatchCount];
std::atomic<bool> g_disabled[kWatchCount];

std::atomic<bool> g_in_handler{false};
std::atomic<bool> g_started{false};

// libc 里的真实 sigaction：绕开 libsigchain 的信号链，直接改内核处理者。
SigactionFn g_real_sigaction = nullptr;

box::io::HookSlot<PrctlFn> g_prctl;

// ---------------------------------------------------------------------------
// 小工具
// ---------------------------------------------------------------------------

int slot_of(int signo) {
    for (size_t i = 0; i < kWatchCount; ++i) {
        if (kWatchSignals[i] == signo) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void dispatch(int signo, siginfo_t *info, void *ucontext);

bool is_our_dispatch(const struct sigaction *action) {
    return action != nullptr && (action->sa_flags & SA_SIGINFO) != 0 &&
           action->sa_sigaction == dispatch;
}

const char *signal_name(int signo) {
    switch (signo) {
        case SIGBUS:
            return "SIGBUS";
        case SIGSEGV:
            return "SIGSEGV";
        case SIGILL:
            return "SIGILL";
        case SIGFPE:
            return "SIGFPE";
        case SIGABRT:
            return "SIGABRT";
        case SIGTRAP:
            return "SIGTRAP";
        default:
            return "SIG?";
    }
}

const char *code_name(int signo, int code) {
    switch (signo) {
        case SIGBUS:
            switch (code) {
                case BUS_ADRALN:
                    return "BUS_ADRALN";
                case BUS_ADRERR:
                    return "BUS_ADRERR";
                case BUS_OBJERR:
                    return "BUS_OBJERR";
                case BUS_MCEERR_AR:
                    return "BUS_MCEERR_AR";
                case BUS_MCEERR_AO:
                    return "BUS_MCEERR_AO";
                default:
                    break;
            }
            break;
        case SIGSEGV:
            switch (code) {
                case SEGV_MAPERR:
                    return "SEGV_MAPERR";
                case SEGV_ACCERR:
                    return "SEGV_ACCERR";
                case SEGV_BNDERR:
                    return "SEGV_BNDERR";
                case SEGV_PKUERR:
                    return "SEGV_PKUERR";
                default:
                    break;
            }
            break;
        case SIGILL:
            switch (code) {
                case ILL_ILLOPC:
                    return "ILL_ILLOPC";
                case ILL_ILLOPN:
                    return "ILL_ILLOPN";
                case ILL_ILLADR:
                    return "ILL_ILLADR";
                case ILL_ILLTRP:
                    return "ILL_ILLTRP";
                case ILL_PRVOPC:
                    return "ILL_PRVOPC";
                case ILL_PRVREG:
                    return "ILL_PRVREG";
                case ILL_COPROC:
                    return "ILL_COPROC";
                case ILL_BADSTK:
                    return "ILL_BADSTK";
                default:
                    break;
            }
            break;
        case SIGFPE:
            switch (code) {
                case FPE_INTDIV:
                    return "FPE_INTDIV";
                case FPE_INTOVF:
                    return "FPE_INTOVF";
                case FPE_FLTDIV:
                    return "FPE_FLTDIV";
                case FPE_FLTOVF:
                    return "FPE_FLTOVF";
                case FPE_FLTUND:
                    return "FPE_FLTUND";
                case FPE_FLTRES:
                    return "FPE_FLTRES";
                case FPE_FLTINV:
                    return "FPE_FLTINV";
                case FPE_FLTSUB:
                    return "FPE_FLTSUB";
                default:
                    break;
            }
            break;
        default:
            break;
    }

    switch (code) {
        case SI_USER:
            return "SI_USER";
        case SI_QUEUE:
            return "SI_QUEUE";
        case SI_TIMER:
            return "SI_TIMER";
        case SI_TKILL:
            return "SI_TKILL";
        case SI_KERNEL:
            return "SI_KERNEL";
        default:
            return "code?";
    }
}

// 通过 process_vm_readv 读自身内存：地址非法只会返回 -1/EFAULT，不会像直接解引用
// 那样在信号处理者里再触发一次 SIGSEGV。
bool safe_read(uintptr_t address, void *out, size_t length) {
    struct iovec local{};
    struct iovec remote{};
    local.iov_base = out;
    local.iov_len = length;
    remote.iov_base = reinterpret_cast<void *>(address);
    remote.iov_len = length;
    const long result =
        syscall(__NR_process_vm_readv, static_cast<pid_t>(syscall(__NR_getpid)),
                &local, 1UL, &remote, 1UL, 0UL);
    return result == static_cast<long>(length);
}

// 在 /proc/self/maps 里找包含 address 的那一行。用裸 syscall，绕开 io 模块的路径
// 重定向与 hide 模块的 maps 过滤，拿到的是未加工的真实映射视图。
const char *find_mapping(uintptr_t address, char *out, size_t capacity) {
    if (out == nullptr || capacity == 0) {
        return nullptr;
    }
    const int fd = static_cast<int>(
        syscall(__NR_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0));
    if (fd < 0) {
        return nullptr;
    }

    // 静态缓冲：处理者被 g_in_handler 串行化，同一时刻只有一个线程在用。
    static char buffer[512 * 1024];
    size_t total = 0;
    while (total + 1 < sizeof(buffer)) {
        const long read_bytes =
            syscall(__NR_read, fd, buffer + total, sizeof(buffer) - 1 - total);
        if (read_bytes <= 0) {
            break;
        }
        total += static_cast<size_t>(read_bytes);
    }
    syscall(__NR_close, fd);
    buffer[total] = '\0';

    char *line = buffer;
    while (*line != '\0') {
        char *newline = strchr(line, '\n');
        if (newline == nullptr) {
            break;
        }
        *newline = '\0';

        unsigned long long start = 0;
        unsigned long long end = 0;
        if (sscanf(line, "%llx-%llx", &start, &end) == 2 &&
            address >= static_cast<uintptr_t>(start) &&
            address < static_cast<uintptr_t>(end)) {
            snprintf(out, capacity, "%s", line);
            return out;
        }
        line = newline + 1;
    }
    return nullptr;
}

bool same_action(const struct sigaction &lhs, const struct sigaction &rhs) {
    return lhs.sa_flags == rhs.sa_flags && lhs.sa_sigaction == rhs.sa_sigaction;
}

// 记录一份“被我们替换掉的原始处理者”。池满时保留既有快照不再更新。
void publish_snapshot(int idx, const struct sigaction &action) {
    const unsigned used = g_pool_used[idx].load(std::memory_order_relaxed);
    if (used >= kMaxSnapshots) {
        return;
    }
    Snapshot *snapshot = new (std::nothrow) Snapshot{action};
    if (snapshot == nullptr) {
        return;
    }
    g_pool[idx][used] = snapshot;
    g_pool_used[idx].store(used + 1, std::memory_order_release);
    g_chain[idx].store(snapshot, std::memory_order_release);
}

// 保留原有 mask 与语义标志，只把处理者换成诊断入口，并强制 SA_SIGINFO。
void make_our_action(const struct sigaction &app, struct sigaction *out) {
    memset(out, 0, sizeof(*out));
    out->sa_sigaction = dispatch;
    out->sa_mask = app.sa_mask;
    out->sa_flags =
        (app.sa_flags & (SA_RESTART | SA_NODEFER | SA_ONSTACK | SA_RESETHAND)) |
        SA_SIGINFO;
}

void log_app_handler(const char *what, int signo, const struct sigaction &app) {
    void *handler = (app.sa_flags & SA_SIGINFO) != 0
                        ? reinterpret_cast<void *>(app.sa_sigaction)
                        : reinterpret_cast<void *>(app.sa_handler);
    const char *name = "?";
    const char *library = "?";
    Dl_info info{};
    if (handler == reinterpret_cast<void *>(SIG_DFL) ||
        handler == reinterpret_cast<void *>(SIG_IGN)) {
        name = handler == reinterpret_cast<void *>(SIG_IGN) ? "SIG_IGN" : "SIG_DFL";
        library = "-";
    } else if (handler != nullptr && dladdr(handler, &info) != 0) {
        name = info.dli_sname != nullptr ? info.dli_sname : "?";
        library = info.dli_fname != nullptr ? info.dli_fname : "?";
    }
    LOGI("fatal: %s signal=%s(%d) prevHandler=%p (%s in %s) flags=0x%x", what,
         signal_name(signo), signo, handler, name, library, app.sa_flags);
}

// ---------------------------------------------------------------------------
// 回溯
// ---------------------------------------------------------------------------

void log_backtrace(uintptr_t pc, uintptr_t fp, uintptr_t lr, uintptr_t sp) {
    uintptr_t frames[28];
    size_t count = 0;
    frames[count++] = pc;
    if (lr != 0) {
        frames[count++] = lr;
    }

    // arm64 帧链：x29 指向 [prev_fp][ret_addr]；一律用 safe_read，坏指针只放弃。
    uintptr_t cursor = fp;
    while (count < sizeof(frames) / sizeof(frames[0]) && cursor != 0) {
        if ((cursor & 0xf) != 0 || cursor < sp || cursor > sp + (32u << 20)) {
            break;
        }
        uintptr_t next = 0;
        uintptr_t ret = 0;
        if (!safe_read(cursor, &next, sizeof(next)) ||
            !safe_read(cursor + sizeof(uintptr_t), &ret, sizeof(ret))) {
            break;
        }
        if (ret == 0) {
            break;
        }
        frames[count++] = ret;
        if (next <= cursor) {
            break;
        }
        cursor = next;
    }

    for (size_t i = 0; i < count; ++i) {
        Dl_info info{};
        const char *symbol = "?";
        const char *library = "?";
        unsigned long symbol_offset = 0;
        unsigned long module_offset = 0;
        if (dladdr(reinterpret_cast<void *>(frames[i]), &info) != 0) {
            if (info.dli_sname != nullptr) {
                symbol = info.dli_sname;
            }
            if (info.dli_fname != nullptr) {
                library = info.dli_fname;
            }
            if (info.dli_saddr != nullptr) {
                symbol_offset = static_cast<unsigned long>(
                    frames[i] - reinterpret_cast<uintptr_t>(info.dli_saddr));
            }
            if (info.dli_fbase != nullptr) {
                // 符号被 strip 时 symbol 是 "?"，模块内偏移才是唯一能带回去定位的东西。
                module_offset = static_cast<unsigned long>(
                    frames[i] - reinterpret_cast<uintptr_t>(info.dli_fbase));
            }
        }
        LOGE("fatal:   #%02zu pc=%p %s (%s+0x%lx module+0x%lx)", i,
             reinterpret_cast<void *>(frames[i]), symbol, library, symbol_offset,
             module_offset);
    }
}

// ---------------------------------------------------------------------------
// 派发与链回
// ---------------------------------------------------------------------------

void chain_to_original(int idx, int signo, siginfo_t *info, void *ucontext) {
    // 兜底：万一链回来的处理者又调用了我们（例如 libsigchain 把我们加进了它的链），
    // 这里切断递归，直接走默认动作，避免栈溢出。
    static thread_local bool chaining = false;
    struct ChainGuard {
        bool &flag;
        explicit ChainGuard(bool &value) : flag(value) {
            flag = true;
        }
        ~ChainGuard() {
            flag = false;
        }
    };

    if (!chaining && idx >= 0) {
        ChainGuard guard(chaining);
        Snapshot *snapshot = g_chain[idx].load(std::memory_order_acquire);
        if (snapshot != nullptr) {
            const struct sigaction &app = snapshot->action;
            if ((app.sa_flags & SA_SIGINFO) != 0) {
                if (reinterpret_cast<void *>(app.sa_sigaction) ==
                    reinterpret_cast<void *>(SIG_IGN)) {
                    return;
                }
                if (app.sa_sigaction != nullptr &&
                    reinterpret_cast<void *>(app.sa_sigaction) !=
                        reinterpret_cast<void *>(SIG_DFL)) {
                    app.sa_sigaction(signo, info, ucontext);
                    return;
                }
            } else {
                if (app.sa_handler == SIG_IGN) {
                    return;
                }
                if (app.sa_handler != nullptr && app.sa_handler != SIG_DFL) {
                    app.sa_handler(signo);
                    return;
                }
            }
        }
    }

    // 没人处理：恢复默认动作后重抛，让内核/debuggerd 按原样收尾。
    struct sigaction fallback;
    memset(&fallback, 0, sizeof(fallback));
    fallback.sa_handler = SIG_DFL;
    sigemptyset(&fallback.sa_mask);
    if (g_real_sigaction != nullptr) {
        g_real_sigaction(signo, &fallback, nullptr);
    }
    syscall(__NR_tgkill, static_cast<pid_t>(syscall(__NR_getpid)),
            static_cast<pid_t>(syscall(__NR_gettid)), signo);
    syscall(__NR_exit_group, 128 + signo);
}

bool should_log(int idx, int signo, uintptr_t fault_address) {
    if (idx < 0) {
        return false;
    }
    // SIGSEGV：ART 的隐式空指针检查是常态（fault 地址是 null + 小偏移），
    // 只报“不像空指针”的那些；其余原样链回 libsigchain。
    if (signo == SIGSEGV && fault_address < 0x10000) {
        return false;
    }
    const unsigned logged = g_logged[idx].load(std::memory_order_relaxed);
    if (logged >= kLogBudget) {
        return false;
    }
    g_logged[idx].store(logged + 1, std::memory_order_relaxed);
    return true;
}

void log_fault(int idx, int signo, siginfo_t *info, void *ucontext) {
    const uintptr_t fault_address =
        info != nullptr ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
    const pid_t tid = static_cast<pid_t>(syscall(__NR_gettid));

    char thread_name[32] = {0};
    syscall(__NR_prctl, PR_GET_NAME, reinterpret_cast<unsigned long>(thread_name),
            0UL, 0UL, 0UL);

    uintptr_t pc = 0;
    uintptr_t lr = 0;
    uintptr_t sp = 0;
    uintptr_t fp = 0;
#if defined(__aarch64__)
    if (ucontext != nullptr) {
        const ucontext_t *context = static_cast<const ucontext_t *>(ucontext);
        pc = static_cast<uintptr_t>(context->uc_mcontext.pc);
        lr = static_cast<uintptr_t>(context->uc_mcontext.regs[30]);
        sp = static_cast<uintptr_t>(context->uc_mcontext.sp);
        fp = static_cast<uintptr_t>(context->uc_mcontext.regs[29]);
    }
#else
    (void)ucontext;
#endif

    LOGE("fatal: signal=%s(%d) code=%s(%d) faultAddr=%p tid=%d thread=\"%s\"",
         signal_name(signo), signo,
         info != nullptr ? code_name(signo, info->si_code) : "?",
         info != nullptr ? info->si_code : 0, reinterpret_cast<void *>(fault_address),
         tid, thread_name);
    LOGE("fatal:   pc=%p lr=%p sp=%p fp=%p", reinterpret_cast<void *>(pc),
         reinterpret_cast<void *>(lr), reinterpret_cast<void *>(sp),
         reinterpret_cast<void *>(fp));

    char mapping[512];
    if (fault_address != 0 && find_mapping(fault_address, mapping, sizeof(mapping)) != nullptr) {
        LOGE("fatal:   fault mapping: %s", mapping);
    } else if (fault_address != 0) {
        LOGE("fatal:   fault mapping: <none>");
    }
    if (pc != 0 && find_mapping(pc, mapping, sizeof(mapping)) != nullptr) {
        LOGE("fatal:   pc mapping:    %s", mapping);
    }

    log_backtrace(pc, fp, lr, sp);

    if (idx >= 0) {
        Snapshot *snapshot = g_chain[idx].load(std::memory_order_acquire);
        if (snapshot != nullptr) {
            log_app_handler("chained", signo, snapshot->action);
        }
    }
}

void dispatch(int signo, siginfo_t *info, void *ucontext) {
    const int idx = slot_of(signo);

    // 同一个线程重入（处理者里又崩了）时不再打印，直接按原语义链回去。
    if (!g_in_handler.exchange(true, std::memory_order_acq_rel)) {
        const uintptr_t fault_address =
            info != nullptr ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
        if (should_log(idx, signo, fault_address)) {
            log_fault(idx, signo, info, ucontext);
        }
        g_in_handler.store(false, std::memory_order_release);
    }

    chain_to_original(idx, signo, info, ucontext);
}

// ---------------------------------------------------------------------------
// 守卫：确保内核处理者一直是我们的 dispatch
// ---------------------------------------------------------------------------

void ensure_installed(int idx) {
    if (idx < 0 || g_real_sigaction == nullptr) {
        return;
    }
    if (g_disabled[idx].load(std::memory_order_relaxed)) {
        return;
    }
    const int signo = kWatchSignals[idx];

    struct sigaction current;
    memset(&current, 0, sizeof(current));
    if (g_real_sigaction(signo, nullptr, &current) != 0) {
        return;
    }
    if (is_our_dispatch(&current)) {
        return;
    }

    struct sigaction ours;
    make_our_action(current, &ours);
    if (g_real_sigaction(signo, &ours, nullptr) != 0) {
        LOGW("fatal: install handler for %s failed: %s", signal_name(signo),
             strerror(errno));
        return;
    }

    // 自检：只有确认内核处理者确实是我们，链回 current 才安全。
    // 如果 dlsym(libc) 仍被 libsigchain 抢占，我们会被塞进它的信号链，
    // 此时链回 current（= libsigchain 自己的 dispatcher）会无限递归——
    // 这种情况直接回滚并放弃该信号，宁可不诊断也不改变原有行为。
    struct sigaction installed;
    memset(&installed, 0, sizeof(installed));
    if (g_real_sigaction(signo, nullptr, &installed) != 0 ||
        !is_our_dispatch(&installed)) {
        LOGW("fatal: kernel handler for %s is not ours (libsigchain still interposes); "
             "rolling back and giving up on this signal",
             signal_name(signo));
        g_real_sigaction(signo, &current, nullptr);
        g_disabled[idx].store(true, std::memory_order_release);
        return;
    }

    Snapshot *previous = g_chain[idx].load(std::memory_order_acquire);
    const bool changed = previous == nullptr || !same_action(previous->action, current);
    if (changed) {
        publish_snapshot(idx, current);
        log_app_handler(g_took_over[idx].load(std::memory_order_relaxed)
                            ? "re-assert"
                            : "installed",
                        signo, current);
    } else if (!g_took_over[idx].load(std::memory_order_relaxed)) {
        log_app_handler("installed", signo, current);
    }
    g_took_over[idx].store(true, std::memory_order_release);
}

void *watchdog(void *) {
    for (int tick = 0;; ++tick) {
        for (size_t i = 0; i < kWatchCount; ++i) {
            ensure_installed(static_cast<int>(i));
        }
        struct timespec delay{};
        delay.tv_sec = 0;
        delay.tv_nsec = (tick < kFastTicks ? kFastIntervalMs : kSlowIntervalMs) * 1000000L;
        nanosleep(&delay, nullptr);
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// prctl：只记录，不改变行为
// ---------------------------------------------------------------------------

int hooked_prctl(int option, unsigned long arg2, unsigned long arg3,
                 unsigned long arg4, unsigned long arg5) {
    PrctlFn real = g_prctl.get();
    if (option == PR_SET_DUMPABLE) {
        LOGW("fatal: prctl(PR_SET_DUMPABLE, %lu) tid=%d (0 会关闭 tombstone/退出 trace)",
             arg2, static_cast<int>(syscall(__NR_gettid)));
    }
    if (real != nullptr) {
        return real(option, arg2, arg3, arg4, arg5);
    }
    return static_cast<int>(syscall(__NR_prctl, option, arg2, arg3, arg4, arg5));
}

// ---------------------------------------------------------------------------
// 安装
// ---------------------------------------------------------------------------

// cmdline 以 ":p<数字>" 结尾 => 访客 stub 进程；宿主主进程不做信号拦截。
bool is_stub_process() {
    char buffer[256] = {0};
    const int fd = static_cast<int>(
        syscall(__NR_openat, AT_FDCWD, "/proc/self/cmdline", O_RDONLY | O_CLOEXEC, 0));
    if (fd < 0) {
        return false;
    }
    const long length = syscall(__NR_read, fd, buffer, sizeof(buffer) - 1);
    syscall(__NR_close, fd);
    if (length <= 0) {
        return false;
    }
    const char *name = buffer;
    const size_t name_length = strnlen(name, static_cast<size_t>(length));
    if (name_length < 3 || name[name_length - 1] < '0' || name[name_length - 1] > '9') {
        return false;
    }
    size_t index = name_length;
    while (index > 0 && name[index - 1] >= '0' && name[index - 1] <= '9') {
        --index;
    }
    return index >= 2 && name[index - 1] == 'p' && name[index - 2] == ':';
}

}  // namespace

void preload_init() {
    if (g_started.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    if (!is_stub_process()) {
        LOGI("fatal: not a stub process; signal watch skipped");
        return;
    }

    // dlsym 到 libc.so 自身作用域里的 sigaction：libsigchain 在默认命名空间里
    // 抢占的是那个符号，这里刻意绕开它，直接作用于内核处理者。
    void *libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    if (libc == nullptr) {
        LOGE("fatal: dlopen libc.so failed: %s", dlerror());
        return;
    }
    g_real_sigaction = reinterpret_cast<SigactionFn>(dlsym(libc, "sigaction"));
    if (g_real_sigaction == nullptr) {
        LOGE("fatal: unable to resolve libc sigaction; signal watch disabled");
        return;
    }
    // 默认命名空间里的 sigaction 通常被 libsigchain 抢占；两者不同才说明我们拿到
    // 的是 libc 自己的实现（能绕开信号链直接改内核处理者）。
    void *interposed = dlsym(RTLD_DEFAULT, "sigaction");
    LOGI("fatal: sigaction libcOwn=%p default=%p (interposed=%s)", g_real_sigaction,
         interposed, interposed != g_real_sigaction ? "yes" : "no");

    // prctl 只用于记录 ACE 是否关掉了 tombstone，装不上不影响主功能。
    if (!box::io::install_hook_slot<PrctlFn>(dlsym(RTLD_DEFAULT, "prctl"), hooked_prctl,
                                             g_prctl, "prctl")) {
        LOGW("fatal: unable to hook prctl; dumpable logging disabled");
    }

    for (size_t i = 0; i < kWatchCount; ++i) {
        ensure_installed(static_cast<int>(i));
    }

    pthread_t thread;
    if (pthread_create(&thread, nullptr, watchdog, nullptr) == 0) {
        // 刻意不改线程名：反外挂会枚举线程，多出一个可疑名字反而容易触发检测。
        pthread_detach(thread);
    } else {
        LOGW("fatal: unable to start signal watchdog; single-shot install only");
    }
    LOGI("fatal: signal watch installed");
}

}  // namespace box::fatal
