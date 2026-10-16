#include "quit.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../log.h"

// 终止广播：宿主 -> 访客进程树的“自杀指令”通道。
//
// 代码分两半，两半都编译进 libvmpreload.so，因此宿主和访客共用一份实现：
//
//   [接收侧] install_receiver()     每个进程在 preload 阶段装好信号处理者；
//   [发送侧] broadcast(pids, n)     宿主管线进程扫进程树并 sigqueue 广播。
//
// 详情见 quit.h。
namespace box::quit {
namespace {

// 广播用的实时信号。
//
// 为什么是 SIGRTMIN+n：实时信号可以排队、可以带 sival_int 负载，而且默认动作是 Term，
// 即使目标进程还没来得及装 handler（preload 极早期）也会被直接打死，不会漏网。
// bionic 把 [SIGRTMIN, SIGRTMIN+2] 留给自己，因此从 +6 开始取；Perfetto/heapprofd 之类
// 若也用了同一个号，本模块的 handler 在 magic 不匹配时会“恢复原处理者并重抛”，
// 行为与未安装时一致，不会抢走别人的信号语义。
int quit_signal() {
    int signal = SIGRTMIN + 6;
    if (signal > SIGRTMAX) {
        signal = SIGRTMAX;
    }
    if (signal < 1) {
        signal = SIGUSR2;
    }
    return signal;
}

// sigqueue 携带的负载。收到 SI_QUEUE 且 sival_int 等于该值才认定为“广播”，
// 否则视为无关的实时信号，链回原处理者。
constexpr int kQuitMagic = 0x424F584A;  // "BOXJ"

// 触发崩溃前先恢复为内核默认动作的信号集合。
// ART/libsigchain/反外挂/crash reporter 都可能给这些信号装处理者让进程“活下来”，
// 不恢复默认动作的话，空指针写未必真的能打死进程。
constexpr int kFatalSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE,
                                 SIGABRT, SIGTRAP, SIGSYS};

std::atomic<bool> g_installed{false};
std::atomic<bool> g_has_previous{false};
struct sigaction g_previous {};

// 真正的 libc sigaction。
//
// Android 上 ART 的 libsigchain 会 interpose "sigaction"：直接调用只会在它的信号链上
// 挂一层（由 libsigchain 决定何时回调我们的处理者）。而 crash_current_process() 需要的
// 是把致命信号恢复成**内核层面**的默认动作，否则反外挂/crash reporter 的处理者仍可能
// 抢先接住空指针写。因此这里显式从 libc.so 取符号，解析结果在 install_receiver() 里
// 一次性写入（不在信号处理者里做 dlsym——那不是异步信号安全的操作）。
using SigactionFn = int (*)(int, const struct sigaction *, struct sigaction *);
std::atomic<SigactionFn> g_real_sigaction{nullptr};

int apply_sigaction(int signo, const struct sigaction *action, struct sigaction *old) {
    const SigactionFn fn = g_real_sigaction.load(std::memory_order_acquire);
    if (fn != nullptr) {
        return fn(signo, action, old);
    }
    return sigaction(signo, action, old);
}

// ---------------------------------------------------------------------------
// 接收侧
// ---------------------------------------------------------------------------

void reset_fatal_signals_to_default() {
    for (const int signo : kFatalSignals) {
        struct sigaction action {};
        action.sa_handler = SIG_DFL;
        sigemptyset(&action.sa_mask);
        // SA_RESETHAND：即便有别的线程在毫米级窗口里重新装回处理者，也只生效一次。
        action.sa_flags = SA_RESETHAND;
        apply_sigaction(signo, &action, nullptr);
    }
}

// 广播的信号处理者。异步信号安全：只做 magic 校验 + 崩溃。
void quit_signal_handler(int signo, siginfo_t *info, void * /*ucontext*/) {
    if (info != nullptr && info->si_code == SI_QUEUE &&
        info->si_value.sival_int == kQuitMagic) {
        crash_current_process();
        return;  // crash_current_process() 是 [[noreturn]]，这里只是给编译器看。
    }

    // 不是我们的广播：恢复安装前的处理者，再把信号原样重抛，
    // 让原来的 handler / 默认动作照常接手，行为与未安装时完全一致。
    if (g_has_previous.load(std::memory_order_acquire)) {
        const struct sigaction previous = g_previous;
        apply_sigaction(signo, &previous, nullptr);
        syscall(__NR_tgkill, static_cast<pid_t>(syscall(__NR_getpid)),
                static_cast<pid_t>(syscall(__NR_gettid)), signo);
    } else {
        struct sigaction action {};
        action.sa_handler = SIG_DFL;
        sigemptyset(&action.sa_mask);
        apply_sigaction(signo, &action, nullptr);
        syscall(__NR_tgkill, static_cast<pid_t>(syscall(__NR_getpid)),
                static_cast<pid_t>(syscall(__NR_gettid)), signo);
    }
}

// ---------------------------------------------------------------------------
// /proc 进程树枚举
// ---------------------------------------------------------------------------

// 全部走裸 syscall：本模块编译进 libvmpreload.so，而 libvmpreload.so 里还有
// io 模块的 open/read 等 inline hook，绕开 libc 可以保证枚举 /proc 不被重定向。
int raw_open_readonly(const char *path) {
    return static_cast<int>(
        syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0));
}

long raw_read(int fd, void *buffer, size_t size) {
    return syscall(__NR_read, fd, buffer, size);
}

bool read_small_file(const char *path, char *buffer, size_t size, ssize_t *length) {
    const int fd = raw_open_readonly(path);
    if (fd < 0) {
        return false;
    }
    const long got = raw_read(fd, buffer, size - 1);
    syscall(__NR_close, fd);
    if (got <= 0) {
        return false;
    }
    buffer[got] = '\0';
    if (length != nullptr) {
        *length = got;
    }
    return true;
}

// /proc/<pid>/stat 的第 4 个字段是 ppid。comm 字段可能包含空格和括号，
// 因此从**最后一个** ')' 之后再切分。
pid_t read_ppid(pid_t pid) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/stat", pid);
    char buffer[512];
    if (!read_small_file(path, buffer, sizeof(buffer), nullptr)) {
        return -1;
    }
    char *closing = strrchr(buffer, ')');
    if (closing == nullptr) {
        return -1;
    }
    char *cursor = closing + 1;
    while (*cursor == ' ') {
        ++cursor;
    }
    while (*cursor != '\0' && *cursor != ' ') {  // 跳过 state
        ++cursor;
    }
    while (*cursor == ' ') {
        ++cursor;
    }
    if (*cursor == '\0') {
        return -1;
    }
    return static_cast<pid_t>(strtol(cursor, nullptr, 10));
}

// /proc/<pid>/cmdline 的 argv0。
std::string read_argv0(pid_t pid) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    char buffer[512];
    ssize_t length = 0;
    if (!read_small_file(path, buffer, sizeof(buffer), &length) || length <= 0) {
        return {};
    }
    return std::string(buffer, strnlen(buffer, static_cast<size_t>(length)));
}

// cmdline 以 ":p<数字>" 结尾 => 访客 stub 进程（与 fatal 模块的口径一致）。
bool is_stub_name(const std::string &name) {
    const size_t length = name.size();
    if (length < 3 || name[length - 1] < '0' || name[length - 1] > '9') {
        return false;
    }
    size_t index = length;
    while (index > 0 && name[index - 1] >= '0' && name[index - 1] <= '9') {
        --index;
    }
    return index >= 2 && name[index - 1] == 'p' && name[index - 2] == ':';
}

bool is_numeric_name(const char *name) {
    if (name == nullptr || *name == '\0') {
        return false;
    }
    for (const char *cursor = name; *cursor != '\0'; ++cursor) {
        if (*cursor < '0' || *cursor > '9') {
            return false;
        }
    }
    return true;
}

// /proc/<pid>/environ 里是否带访客标记（BOX_VM_PRELOAD=1）。
//
// 为什么还要看 environ：宿主的 exec hook 把该变量写进访客环境，而环境块会**跨 exec 继承**。
// 于是：
//   - stub 进程（com.xxx:p0）带标记；
//   - stub exec 出来的原生子进程（例如 ACE 的守护进程）即使 cmdline 被 setArgV0 改名，
//     环境块里依然带标记；
//   - 即使某个进程被 reparent 到 init(1)、不再出现在 ppid 树里，只要它还活着，
//     用这个标记依然能把它捞出来——这正是“顽固进程”最需要的兜底。
bool has_preload_marker(pid_t pid) {
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/environ", pid);
    const int fd = raw_open_readonly(path);
    if (fd < 0) {
        return false;  // 目标设了 PR_SET_DUMPABLE=0 或已退出，只能靠 cmdline 兜底
    }
    // 环境块一般几 KB；这里一次读满，读不完的部分宁可漏判也不做复杂拼接。
    // （漏判只会让该进程退回 ppid 树遍历，不会误伤无关进程。）
    char buffer[8192];
    const long got = raw_read(fd, buffer, sizeof(buffer) - 1);
    syscall(__NR_close, fd);
    if (got <= 0) {
        return false;
    }

    constexpr char kMarker[] = "BOX_VM_PRELOAD=1";
    constexpr size_t kMarkerLength = sizeof(kMarker) - 1;

    // 环境块用 '\0' 分隔变量，strstr 会在第一个变量后就停住，因此手动逐条切分。
    const char *cursor = buffer;
    const char *end = buffer + got;
    while (cursor < end) {
        const size_t length = strnlen(cursor, static_cast<size_t>(end - cursor));
        if (length == 0) {
            ++cursor;  // 变量之间的结束符
            continue;
        }
        if (length == kMarkerLength && memcmp(cursor, kMarker, kMarkerLength) == 0) {
            return true;
        }
        cursor += length + 1;
    }
    return false;
}

// 该 pid 是否是我们注入过的访客进程。
bool is_guest_process(pid_t pid) {
    if (is_stub_name(read_argv0(pid))) {
        return true;
    }
    return has_preload_marker(pid);
}

struct ProcTree {
    // pid -> ppid（读不到 ppid 时是 -1）
    std::unordered_map<pid_t, pid_t> parent;
};

// 遍历一次 /proc，只取 ppid 关系。
// 刻意不在这里读 cmdline/environ：那样每个进程都要多读几 KB，而调用点（进程终止）
// 可能一次广播几百个进程。访客标记的判定推迟到真正需要它的地方（见 broadcast）。
void collect_proc_tree(ProcTree &tree) {
    DIR *proc = opendir("/proc");
    if (proc == nullptr) {
        LOGW("quit: opendir(/proc) failed: %s", strerror(errno));
        return;
    }
    while (struct dirent *entry = readdir(proc)) {
        if (!is_numeric_name(entry->d_name)) {
            continue;
        }
        const pid_t pid = static_cast<pid_t>(atoi(entry->d_name));
        if (pid <= 1) {
            continue;
        }
        tree.parent[pid] = read_ppid(pid);
    }
    closedir(proc);
}

// 从 seeds 出发，把全部后代 pid 收集到 out（不含 seeds 自身）。
void collect_descendants(
    const ProcTree &tree,
    const std::vector<pid_t> &seeds,
    std::unordered_set<pid_t> &out) {
    std::unordered_map<pid_t, std::vector<pid_t>> children;
    for (const auto &item : tree.parent) {
        if (item.second > 0) {
            children[item.second].push_back(item.first);
        }
    }
    std::vector<pid_t> stack = seeds;
    while (!stack.empty()) {
        const pid_t current = stack.back();
        stack.pop_back();
        const auto found = children.find(current);
        if (found == children.end()) {
            continue;
        }
        for (const pid_t child : found->second) {
            if (out.insert(child).second) {
                stack.push_back(child);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// 发送侧
// ---------------------------------------------------------------------------

bool send_quit(pid_t pid) {
    // 先 SIGCONT：被冻结（SIGSTOP / cgroup freezer / 反外挂暂停）的进程会把实时信号
    // 一直挂在 pending 队列里不处理，进程也就“杀不掉”。先唤醒再投递。
    kill(pid, SIGCONT);  // 忽略失败：进程可能已退出或不接受该信号

    union sigval value {};
    value.sival_int = kQuitMagic;
    if (sigqueue(pid, quit_signal(), value) == 0) {
        return true;
    }
    // sigqueue 在个别内核/配额场景下会失败（EAGAIN：实时信号队列满）。
    // 退回 kill：目标进程没装 handler 时默认动作是 Term，同样能打死；
    // 装了 handler 时 magic 不匹配会被链回原处理者，不会误崩。
    return kill(pid, quit_signal()) == 0;
}

// 广播之后的兜底收割：给接收端一点时间完成“自杀”（处理者里触发空指针写 -> SIGSEGV
// -> tombstone），之后仍然活着的进程说明信号被屏蔽/没跑到处理者，直接用 SIGKILL 收掉。
//
// 为什么不立刻 SIGKILL：立刻杀会让 SIGKILL 抢在实时信号处理者之前，进程虽然死了，
// 却不是以 native crash 收场，也就拿不到 tombstone / ApplicationExitInfo 里的崩溃死因，
// 而“让进程以崩溃方式退出”正是本机制想要的效果。
void schedule_fallback_kill(std::vector<pid_t> targets) {
    try {
        std::thread([targets = std::move(targets)]() {
            struct timespec pause {};
            pause.tv_sec = 0;
            pause.tv_nsec = 300L * 1000 * 1000;  // 300ms
            nanosleep(&pause, nullptr);

            int killed = 0;
            for (const pid_t pid : targets) {
                // kill(pid, 0) 只做存活/权限探测；已退出的进程会返回 ESRCH。
                if (kill(pid, 0) == 0) {
                    kill(pid, SIGKILL);
                    ++killed;
                }
            }
            if (killed > 0) {
                LOGW("quit: fallback SIGKILL swept %d still-alive process(es)", killed);
            }
        }).detach();
    } catch (...) {
        // 线程创建失败（极端内存压力）：退化为不做兜底。
        // 调用方（Java 侧）在没有成功投递时仍然会走常规 killProcess。
        LOGW("quit: failed to spawn fallback killer thread");
    }
}

// ---------------------------------------------------------------------------
// 控制通道（AF_UNIX 抽象套接字）
// ---------------------------------------------------------------------------
//
// 为什么信号之外还要一条通道：信号是“投递”而不是“调用”。
//   - 目标进程可以把该信号屏蔽掉：只要**所有线程**都屏蔽了 SIGRTMIN+6，实时信号就只会
//     一直挂在 pending 队列里，永远不产生崩溃（反外挂/加固框架会成片屏蔽实时信号）；
//   - 目标进程可以给该信号装 SIG_IGN；
//   - 信号不带“谁该收”的语义，只能靠 /proc 扫描猜目标，而 vApp exec 出的原生进程
//     （例如 `sleep 1000`）环境块可能被清空或改写，猜错就漏。
//
// 控制通道补上这一环：每个被注入 libvmpreload.so 的进程在初始化时主动 connect() 宿主，
// 之后**阻塞在 recv() 上**等命令；宿主往这条连接写一个字节，接收端一定会有人处理——
// 这才是严格意义上的“主进程向子进程发送调用”。顺带解决识别问题：连接是对方自己发起的，
// “能连上”本身就是“本进程带着 libvmpreload.so”的最强证据，不再依赖环境标记。
//
// 通道与信号同时使用、互为兜底：通道负责“必崩”，信号负责“连不上的也要死”。

// 命令字节。目前只有一种：立即崩溃。
constexpr unsigned char kChannelCommandCrash = 'Q';
// 握手魔数，避免把别的进程误当成自己的客户端。
constexpr int32_t kChannelMagic = 0x424F5143;  // "BOQC"
// 客户端上限：正常设备上访客进程数是几十个，512 足够，同时防止异常连接把表撑爆。
constexpr size_t kChannelMaxClients = 512;
// 握手标志位：本进程环境块里带 BOX_VM_PRELOAD 标记（只是辅助判据，不作为入网门槛）。
constexpr int32_t kClientFlagPreloadEnv = 1 << 0;

struct ClientEntry {
    int fd;
    pid_t pid;
    pid_t ppid;
    int32_t flags;
};

// 线格式：两端是同一份代码/同一 ABI，直接传结构体即可。
struct ChannelHandshake {
    int32_t magic;
    int32_t pid;
    int32_t ppid;
    int32_t flags;
};
static_assert(sizeof(ChannelHandshake) == 16, "handshake layout must stay stable");

std::mutex &clients_mutex() {
    static std::mutex mutex;
    return mutex;
}

std::vector<ClientEntry> &clients() {
    static std::vector<ClientEntry> list;
    return list;
}

// 幂等入口：只允许安装一次（服务端/客户端二选一）。
std::atomic<bool> g_channel_started{false};

void sleep_ms(long milliseconds) {
    struct timespec pause {};
    pause.tv_sec = milliseconds / 1000;
    pause.tv_nsec = (milliseconds % 1000) * 1000000L;
    nanosleep(&pause, nullptr);
}

// 抽象命名空间地址：不落盘、进程退出自动回收。名字里带 uid，
// 避免同一台设备上多个宿主应用（不同 uid）互相串台；
// 访客进程不切换真实 uid（全仓库没有 setresuid/run-as），所以 uid 天然一致。
bool fill_channel_address(struct sockaddr_un &address, socklen_t *length) {
    memset(&address, 0, sizeof(address));
    address.sun_family = AF_UNIX;
    const int written = snprintf(address.sun_path + 1, sizeof(address.sun_path) - 1,
                                 "blackbox.quit.%u", static_cast<unsigned>(getuid()));
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(address.sun_path) - 1) {
        return false;
    }
    *length = static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 +
                                     static_cast<size_t>(written));
    return true;
}

// 一律用 send/recv + MSG_NOSIGNAL：对端已死时 write() 会触发 SIGPIPE，
// 默认动作是 Term，那会把发送方（宿主自己）干掉。
bool socket_send_all(int fd, const void *data, size_t size) {
    const char *cursor = static_cast<const char *>(data);
    size_t remaining = size;
    while (remaining > 0) {
        const ssize_t sent = send(fd, cursor, remaining, MSG_NOSIGNAL);
        if (sent > 0) {
            cursor += sent;
            remaining -= static_cast<size_t>(sent);
            continue;
        }
        if (sent < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

bool socket_recv_all(int fd, void *data, size_t size) {
    char *cursor = static_cast<char *>(data);
    size_t remaining = size;
    while (remaining > 0) {
        const ssize_t got = recv(fd, cursor, remaining, 0);
        if (got > 0) {
            cursor += got;
            remaining -= static_cast<size_t>(got);
            continue;
        }
        if (got < 0 && errno == EINTR) {
            continue;
        }
        return false;
    }
    return true;
}

// 探测客户端是否已经退出：recv(MSG_PEEK) 返回 0 说明对端关闭（进程已死）。
// 协议上客户端在握手之后不再发数据，因此“没有可读数据”就是存活。
bool client_is_dead(int fd) {
    char probe = 0;
    const ssize_t got = recv(fd, &probe, 1, MSG_PEEK | MSG_DONTWAIT);
    if (got == 0) {
        return true;
    }
    if (got < 0) {
        return errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;
    }
    return false;
}

// 调用方必须持有 clients_mutex()。
void prune_clients_locked() {
    std::vector<ClientEntry> &list = clients();
    for (auto it = list.begin(); it != list.end();) {
        if (client_is_dead(it->fd)) {
            close(it->fd);
            it = list.erase(it);
        } else {
            ++it;
        }
    }
}

void forget_clients(const std::vector<int> &fds) {
    if (fds.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(clients_mutex());
    std::vector<ClientEntry> &list = clients();
    for (auto it = list.begin(); it != list.end();) {
        bool dead = false;
        for (const int fd : fds) {
            if (it->fd == fd) {
                dead = true;
                break;
            }
        }
        if (dead) {
            close(it->fd);
            it = list.erase(it);
        } else {
            ++it;
        }
    }
}

bool has_preload_env() {
    const char *enabled = getenv("BOX_VM_PRELOAD");
    return enabled != nullptr && strcmp(enabled, "1") == 0;
}

// 客户端线程：注册到宿主 -> 阻塞等命令 -> 收到 'Q' 就地崩溃。
// 宿主还没起来（例如先启动了访客）、或宿主重启过，都在这里自动重连。
// 重连采用指数退避：正常有宿主时第一次就连上，退避只在异常期生效，
// 避免每个访客进程长期每 500ms 空转一次唤醒。
void channel_client_loop() {
    long backoff_ms = 200;
    for (;;) {
        struct sockaddr_un address {};
        socklen_t length = 0;
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (fd < 0 || !fill_channel_address(address, &length) ||
            connect(fd, reinterpret_cast<const struct sockaddr *>(&address), length) != 0) {
            if (fd >= 0) {
                close(fd);
            }
            sleep_ms(backoff_ms);
            if (backoff_ms < 5000) {
                backoff_ms *= 2;
            }
            continue;
        }
        backoff_ms = 200;

        const ChannelHandshake handshake {
            kChannelMagic,
            static_cast<int32_t>(getpid()),
            static_cast<int32_t>(getppid()),
            has_preload_env() ? kClientFlagPreloadEnv : 0,
        };
        if (!socket_send_all(fd, &handshake, sizeof(handshake))) {
            close(fd);
            sleep_ms(backoff_ms);
            continue;
        }
        LOGI("quit: control channel connected to host (pid %d ppid %d)", handshake.pid,
             handshake.ppid);

        for (;;) {
            unsigned char command = 0;
            const ssize_t got = recv(fd, &command, 1, 0);
            if (got == 1) {
                if (command == kChannelCommandCrash) {
                    LOGI("quit: crash command received over control channel (pid %d)", getpid());
                    crash_current_process();  // [[noreturn]]
                }
                continue;  // 未知命令：忽略，继续等
            }
            if (got < 0 && errno == EINTR) {
                continue;
            }
            break;  // EOF / 出错：宿主没了，重连
        }
        close(fd);
        sleep_ms(200);
    }
}

// 服务端线程：接受客户端注册，维护 fd -> pid 映射表。
void channel_server_loop(int listen_fd) {
    for (;;) {
        const int fd = accept4(listen_fd, nullptr, nullptr, SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            sleep_ms(200);
            continue;
        }

        // 客户端一上来就该写握手。给个接收超时，避免半开连接把 accept 线程占死。
        struct timeval timeout {};
        timeout.tv_sec = 2;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        ChannelHandshake handshake {};
        const bool valid = socket_recv_all(fd, &handshake, sizeof(handshake)) &&
                           handshake.magic == kChannelMagic && handshake.pid > 1;
        timeout.tv_sec = 0;
        timeout.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
        if (!valid) {
            close(fd);
            continue;
        }

        std::lock_guard<std::mutex> lock(clients_mutex());
        prune_clients_locked();
        if (clients().size() >= kChannelMaxClients) {
            LOGW("quit: control channel table is full; dropping pid %d", handshake.pid);
            close(fd);
            continue;
        }
        clients().push_back({fd, handshake.pid, handshake.ppid, handshake.flags});
        LOGI("quit: control channel client registered: pid=%d ppid=%d flags=%d total=%zu",
             handshake.pid, handshake.ppid, handshake.flags, clients().size());
    }
}

// 建立控制通道。二选一：
//   - 本进程是宿主（环境里没有 BOX_VM_PRELOAD）且能 bind 成功 -> 当服务端，只监听不连接；
//   - 其余一切情况（访客、或宿主角色已被占）-> 当客户端连过去。
// 这样访客永远不会抢走宿主的监听地址，而“环境变量丢了但仍被注入”的进程也能自动落到客户端。
void start_channel() {
    if (g_channel_started.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    struct sockaddr_un address {};
    socklen_t length = 0;
    if (!fill_channel_address(address, &length)) {
        LOGW("quit: control channel address unavailable");
        return;
    }

    if (!has_preload_env()) {
        const int listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (listen_fd >= 0) {
            const int bound =
                bind(listen_fd, reinterpret_cast<const struct sockaddr *>(&address), length);
            if (bound == 0 && listen(listen_fd, 16) == 0) {
                LOGI("quit: control channel listening (uid %u, pid %d)",
                     static_cast<unsigned>(getuid()), getpid());
                try {
                    std::thread(channel_server_loop, listen_fd).detach();
                } catch (...) {
                    LOGW("quit: failed to spawn control channel server thread");
                }
                return;  // 宿主绝不把自己登记成客户端（否则全局广播会崩掉宿主自己）
            }
            const int saved = errno;
            close(listen_fd);
            LOGD("quit: control channel bind/listen failed (%s); falling back to client",
                 strerror(saved));
        }
    }

    try {
        std::thread(channel_client_loop).detach();
    } catch (...) {
        LOGW("quit: failed to spawn control channel client thread");
    }
}

std::vector<ClientEntry> snapshot_clients() {
    std::lock_guard<std::mutex> lock(clients_mutex());
    prune_clients_locked();
    return clients();
}

// 经控制通道投递“崩溃”命令；成功投递的 pid 会并入 delivered，返回成功投递数。
int channel_deliver(const std::vector<ClientEntry> &snapshot,
                    const std::unordered_set<pid_t> &targets,
                    bool deliver_to_all,
                    std::unordered_set<pid_t> &delivered) {
    std::vector<int> dead;
    int count = 0;
    for (const ClientEntry &client : snapshot) {
        if (!deliver_to_all && targets.count(client.pid) == 0) {
            continue;
        }
        if (socket_send_all(client.fd, &kChannelCommandCrash, 1)) {
            ++count;
            delivered.insert(client.pid);
            LOGI("quit: control channel command sent to pid %d", client.pid);
        } else {
            dead.push_back(client.fd);
            LOGW("quit: control channel send to pid %d failed: %s", client.pid, strerror(errno));
        }
    }
    forget_clients(dead);
    return count;
}

// 用注册表本身判定“哪些客户端是访客”：
//   直接判据 = cmdline 是 :p<数字> 的 stub 进程，或环境块里带 BOX_VM_PRELOAD；
//   传递判据 = 访客进程的后代同样是访客进程 —— vApp exec 出的 `sleep 1000`
//              即使环境被清空、名字也不是 stub，也能靠这一步被准确归类。
// 宿主自己的其它进程（例如 xin.micro.blackbox:x）既不是 stub 也不是任何访客的后代，
// 因此不会被误判、也就不会被全局广播崩掉。
std::unordered_set<pid_t> classify_guest_clients(const std::vector<ClientEntry> &snapshot) {
    std::unordered_map<pid_t, std::vector<pid_t>> children;
    std::unordered_set<pid_t> guests;
    for (const ClientEntry &client : snapshot) {
        if (client.ppid > 0) {
            children[client.ppid].push_back(client.pid);
        }
        if ((client.flags & kClientFlagPreloadEnv) != 0 || is_stub_name(read_argv0(client.pid))) {
            guests.insert(client.pid);
        }
    }
    std::vector<pid_t> stack(guests.begin(), guests.end());
    while (!stack.empty()) {
        const pid_t current = stack.back();
        stack.pop_back();
        const auto found = children.find(current);
        if (found == children.end()) {
            continue;
        }
        for (const pid_t child : found->second) {
            if (guests.insert(child).second) {
                stack.push_back(child);
            }
        }
    }
    return guests;
}

// 用注册表里客户端自报的 ppid 关系补全后代：跨 exec 也准确，不依赖 /proc。
void expand_targets_from_clients(const std::vector<ClientEntry> &snapshot,
                                 const std::unordered_set<pid_t> &seeds,
                                 std::unordered_set<pid_t> &out) {
    std::unordered_map<pid_t, std::vector<pid_t>> children;
    for (const ClientEntry &client : snapshot) {
        if (client.ppid > 0) {
            children[client.ppid].push_back(client.pid);
        }
    }
    std::vector<pid_t> stack(seeds.begin(), seeds.end());
    while (!stack.empty()) {
        const pid_t current = stack.back();
        stack.pop_back();
        const auto found = children.find(current);
        if (found == children.end()) {
            continue;
        }
        for (const pid_t child : found->second) {
            if (out.insert(child).second) {
                stack.push_back(child);
            }
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// 对外接口
// ---------------------------------------------------------------------------

void crash_current_process() {
    // 1. 把致命信号恢复成内核默认动作，避免反外挂/crash reporter “接住”空指针写。
    reset_fatal_signals_to_default();

    // 2. 解除本线程对这些信号的屏蔽：同步 SIGSEGV 若被屏蔽，行为未定义，
    //    先解除屏蔽保证空指针写一定生效。
    sigset_t unblock;
    sigfillset(&unblock);
    pthread_sigmask(SIG_UNBLOCK, &unblock, nullptr);

    // 3. 真正的空指针写。volatile 保证编译器不会把这次访问优化掉。
    volatile unsigned char *address = nullptr;
    *address = 0;

    // 4. 双保险：SIGSEGV 万一被“跳过”，用非法指令再补一刀。
    __builtin_trap();

    // 5. 最后的兜底：上面全被拦住时至少退出整个线程组。
    //    （正常情况下永不执行到；用 exit_group 而不是 exit，避免只退一个线程。）
    syscall(__NR_exit_group, 139);
    __builtin_unreachable();
}

void install_receiver() {
    if (g_installed.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    // 解析真正的 libc sigaction（见 g_real_sigaction 的说明）。
    // 只在安装阶段做一次，之后 reset_fatal_signals_to_default() 就能安全地免锁取用。
    if (g_real_sigaction.load(std::memory_order_acquire) == nullptr) {
        void *libc = dlopen("libc.so", RTLD_NOW | RTLD_NOLOAD);
        if (libc == nullptr) {
            libc = dlopen("libc.so", RTLD_NOW);
        }
        if (libc != nullptr) {
            g_real_sigaction.store(
                reinterpret_cast<SigactionFn>(dlsym(libc, "sigaction")),
                std::memory_order_release);
        }
    }

    struct sigaction action {};
    action.sa_sigaction = quit_signal_handler;
    action.sa_flags = SA_SIGINFO | SA_RESTART;
    sigemptyset(&action.sa_mask);
    // 处理者自身屏蔽该信号，避免实时信号排队时重入。
    sigaddset(&action.sa_mask, quit_signal());

    struct sigaction previous {};
    if (apply_sigaction(quit_signal(), &action, &previous) != 0) {
        LOGW("quit: sigaction(%d) failed: %s", quit_signal(), strerror(errno));
        g_installed.store(false, std::memory_order_release);
    } else {
        g_previous = previous;
        g_has_previous.store(true, std::memory_order_release);
        LOGI("quit: receiver installed on signal %d in pid %d", quit_signal(), getpid());
    }

    // 控制通道与信号处理者互相独立：即使信号被加固框架屏蔽/改掉，只要这条连接还在，
    // 宿主写一个 'Q' 过来本进程就会崩。两者都装，任一可用即可。
    start_channel();
}

int broadcast(const int *extra_pids, size_t count) {
    const pid_t self = getpid();
    const bool global = (extra_pids == nullptr || count == 0);

    // 0) 控制通道注册表：这是“谁带着 libvmpreload.so 且愿意听命令”的权威名单——
    //    每一条连接都是对方进程自己发起的，比 /proc 扫描 + 环境标记猜测可靠得多。
    const std::vector<ClientEntry> registered = snapshot_clients();
    const std::unordered_set<pid_t> guest_clients = classify_guest_clients(registered);

    ProcTree tree;
    collect_proc_tree(tree);

    // 1) 种子进程：
    //    - 全局模式：全部访客进程（注册表判定 + /proc 扫描兜底）；
    //    - 定向模式：宿主 Java 侧给出的 ProcessRecord.pid 就是权威目标。
    std::vector<pid_t> seeds;
    if (global) {
        seeds.reserve(registered.size() + tree.parent.size());
        for (const pid_t pid : guest_clients) {
            if (pid > 1 && pid != self) {
                seeds.push_back(pid);
            }
        }
        for (const auto &item : tree.parent) {
            if (item.first != self && is_guest_process(item.first)) {
                seeds.push_back(item.first);
            }
        }
        // 宿主自己 exec 出来的访客原生进程（例如 Termux 的 bash）以宿主为父，
        // 即使环境标记丢了也能被 BFS 覆盖到；下面统一剔除宿主自身。
        seeds.push_back(self);
    } else {
        seeds.reserve(count);
        for (size_t i = 0; i < count; ++i) {
            if (extra_pids[i] > 1 && extra_pids[i] != self) {
                seeds.push_back(static_cast<pid_t>(extra_pids[i]));
            }
        }
    }

    std::unordered_set<pid_t> targets;
    collect_descendants(tree, seeds, targets);
    // 注册表里的 ppid 关系比 /proc 更可信（客户端自报，跨 exec 也对）：用同一批种子再补一次。
    expand_targets_from_clients(registered, std::unordered_set<pid_t>(seeds.begin(), seeds.end()),
                                targets);
    // seeds 本身也是目标（collect_descendants 只收后代）。
    for (const pid_t seed : seeds) {
        if (seed > 1) {
            targets.insert(seed);
        }
    }

    // 2) 孤儿访客进程兜底：被 reparent 到 init(1) 的守护进程已经不在任何种子进程的
    //    子孙链上，ppid 树永远走不到它——但它环境块里的 BOX_VM_PRELOAD 标记还在。
    //    这类进程正是“杀不掉”的元凶，因此这里单独把它们捞进来。
    //    定向模式下也这么做：孤儿进程无法归属到具体包，而本机制的目的就是保证
    //    终止之后不残留任何访客进程，所以宁可用“只要带标记的孤儿就一并处理”。
    for (const auto &item : tree.parent) {
        const pid_t pid = item.first;
        if (pid == self || targets.count(pid) != 0) {
            continue;
        }
        const pid_t ppid = item.second;
        const bool orphan = (ppid <= 1) || (tree.parent.count(ppid) == 0);
        if (orphan && is_guest_process(pid)) {
            targets.insert(pid);
        }
    }

    // 3) 先走控制通道：命中即崩，是最可靠的一路。
    //    定向模式下 targets 就是“指定进程 + 它的后代”；全局模式下 targets 已包含全部访客
    //    客户端。宿主自己的进程从来不在 targets 里（种子只来自访客，且自身被排除），
    //    所以宿主不会被自己的广播崩掉。
    std::unordered_set<pid_t> reached;
    const int channel_delivered =
        channel_deliver(registered, targets, /*deliver_to_all=*/false, reached);

    // 4) 再走信号：覆盖没连上通道的进程（未加载本库的、连接被 SELinux 拒掉的、
    //    以及 fork 出来只有处理者没有连接的）。实时信号默认动作是 Term，
    //    因此即使对方没装处理者也会被终止，不会漏。
    std::vector<pid_t> sweep;
    sweep.reserve(targets.size());
    int failed = 0;
    for (const pid_t pid : targets) {
        if (pid == self) {
            continue;
        }
        sweep.push_back(pid);
        if (send_quit(pid)) {
            reached.insert(pid);
        } else {
            ++failed;
            LOGW("quit: sigqueue to pid %d failed: %s", pid, strerror(errno));
        }
    }

    // 兜底清扫：300ms 后把“还在活着”的目标 SIGKILL 掉。它不抢跑——崩溃是首选死法，
    // 这一步只负责收割那些既没连通道、也没能崩掉（例如全程屏蔽了实时信号）的进程。
    if (!sweep.empty()) {
        schedule_fallback_kill(std::move(sweep));
    }

    LOGI("quit: broadcast signal=%d global=%d registered=%zu guests=%zu seeds=%zu targets=%zu "
         "channel=%d delivered=%zu failed=%d",
         quit_signal(), global ? 1 : 0, registered.size(), guest_clients.size(), seeds.size(),
         targets.size(), channel_delivered, reached.size(), failed);
    return static_cast<int>(reached.size());
}

}  // namespace box::quit

extern "C" [[noreturn]] void box_quit_crash_current_process() {
    box::quit::crash_current_process();
}
