#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hide/hide.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <fcntl.h>
#include <limits.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "hook/hook.h"
#include "log.h"

namespace box {
namespace {

// 只跟踪 [0, kMaxTrackedFd) 范围内的 fd。maps 的 fd 不会很大；超出范围的直接透传，
// 避免为每个进程都维护一张巨大的表。
constexpr int kMaxTrackedFd = 1 << 15;

// 每次向内核读取的字节数。跨 read 的半行会被缓冲，因此这里多读一点是正常的。
constexpr size_t kReadChunk = 4096;

using ReadFn = ssize_t (*)(int, void *, size_t);
using CloseFn = int (*)(int);
using LseekFn = off_t (*)(int, off_t, int);

// 一个被识别为 maps / smaps 的 fd 对应一个转换流。
struct MapsStream {
    std::string raw;   // 已从内核读到、还没凑成完整行的字节
    std::string out;   // 已转换好、等待返回给调用方的字节
    bool eof = false;
    // 我们已经从这个 fd 向内核读了多少字节（即内核 fd 偏移应有的值），用来识别
    // fd 号被复用：新 open 的 fd 偏移是 0，靠这个差值就能发现并丢弃旧状态。
    size_t kernel_position = 0;
    bool position_valid = false;

    // smaps：每个 VMA 头后面跟多行明细，只做行级过滤。
    bool smaps = false;
    // 当前 smaps 记录已被过滤器整体隐藏，明细行也要一并丢弃。
    bool suppress_details = false;

    // 转换过程中出过无法恢复的错误（分配失败等）。置位后本流不再做任何改写。
    bool broken = false;
};

// “这个 fd 不是 maps”的缓存标记。用一个静态变量的地址做哨兵，绝不解引用。
int g_ignored_marker;
MapsStream *const kIgnored = reinterpret_cast<MapsStream *>(&g_ignored_marker);

// 保护 fd 表与所有 MapsStream 的内容。只有第一次遇到某个 fd，以及真正读取 maps
// 时才需要拿这把锁；普通 fd 走了缓存，热路径上没有锁。
std::mutex g_mutex;

// 安装互斥：与 g_mutex 分开，避免安装 hook 时触发的 read（Dobby 内部）递归进入
// g_mutex 造成死锁。
std::mutex g_install_mutex;

// 安装时一次性分配，之后不再改动；进程退出时装好的 hook 也不再拆，所以不需要释放。
std::atomic<MapsStream *> *g_streams = nullptr;
int g_fd_capacity = 0;

std::atomic<bool> g_installed{false};
// 只有 close hook 装上以后，才能安全地缓存“某 fd 不是 maps”的结论：fd 关闭后会
// 被复用，若缓存不失效，复用到 maps 的 fd 会被漏掉。
std::atomic<bool> g_cache_negative{false};

Hook::Slot g_read;
Hook::Slot g_close;
Hook::Slot g_lseek;

// maps / smaps 行过滤器与 read / close 观察者，均由其它模块注册，热路径上只读。
std::atomic<Hide::MapsLineFilter> g_line_filter{nullptr};
std::atomic<Hide::ReadSink> g_read_sink{nullptr};
std::atomic<Hide::FdCloseSink> g_fd_close_sink{nullptr};

ReadFn real_read() {
    return reinterpret_cast<ReadFn>(Hook::slot_get(g_read));
}

CloseFn real_close() {
    return reinterpret_cast<CloseFn>(Hook::slot_get(g_close));
}

LseekFn real_lseek() {
    return reinterpret_cast<LseekFn>(Hook::slot_get(g_lseek));
}

// ---------------------------------------------------------------------------
// 行解析
// ---------------------------------------------------------------------------

inline bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

// smaps 的明细行（Size:/Rss:/VmFlags: ...）不以地址开头，只有 VMA 头行是
// “十六进制地址-十六进制地址”。据此区分，用于把被隐藏记录后面的明细一起吞掉。
bool is_vma_header(const std::string &line) {
    size_t pos = 0;
    while (pos < line.size() && is_hex_digit(line[pos])) {
        ++pos;
    }
    return pos > 0 && pos < line.size() && line[pos] == '-';
}

void handle_smaps_line(MapsStream &stream, const std::string &line) {
    if (!is_vma_header(line)) {
        if (!stream.suppress_details) {
            stream.out += line;
        }
        return;
    }

    std::string filtered = line;
    Hide::MapsLineFilter filter = g_line_filter.load(std::memory_order_acquire);
    if (filter != nullptr && filter(filtered)) {
        if (filtered.empty()) {
            stream.suppress_details = true;
            return;
        }
        stream.suppress_details = false;
        stream.out += filtered;
        return;
    }

    stream.suppress_details = false;
    stream.out += line;
}

void handle_line(MapsStream &stream, const std::string &raw_line) {
    if (stream.smaps) {
        handle_smaps_line(stream, raw_line);
        return;
    }
    // 行过滤器可以隐藏（清空）或改写某一行，其余内容原样输出。
    std::string line = raw_line;
    Hide::MapsLineFilter filter = g_line_filter.load(std::memory_order_acquire);
    if (filter != nullptr && filter(line) && line.empty()) {
        return;
    }
    stream.out += line;
}

void mark_broken(MapsStream &stream) {
    if (!stream.broken) {
        stream.broken = true;
        LOGW("map hider: maps conversion failed; this fd now passes through verbatim");
    }
}

// 单行转换的 fail-open 封装：分配失败时回滚到进入前的输出长度，把原始行原样交出，
// 并把这条流标记为 broken。异常绝不能穿过 libc 的 read 到达调用方。
void handle_line_guarded(MapsStream &stream, const std::string &raw_line) {
    if (stream.broken) {
        try {
            stream.out += raw_line;
        } catch (...) {
            // 已降级且仍然放不下：丢掉这一行，但绝不把异常带进 read。
        }
        return;
    }
    const size_t mark = stream.out.size();
    try {
        handle_line(stream, raw_line);
    } catch (...) {
        mark_broken(stream);
        try {
            stream.out.resize(mark);
        } catch (...) {
            // resize 只收缩，正常情况下不会抛；真抛了也只能维持现状。
        }
        try {
            stream.out += raw_line;
        } catch (...) {
            // 连一行都放不下：broken 已置位，后续字节仍会尝试透传。
        }
    }
}

// final=false：只处理完整行，行尾半行留在 raw 里等下次 read。
// final=true ：把残留内容当成最后一行处理。
void process_lines(MapsStream &stream, bool final) {
    if (stream.broken) {
        // 已降级：读到的字节原样交出，不再做任何改写。
        if (!stream.raw.empty()) {
            try {
                stream.out += stream.raw;
            } catch (...) {
                // 追加失败：这条 fd 已经 broken，丢掉这段缓冲也比让异常穿出去好。
            }
            stream.raw.clear();
        }
        return;
    }

    size_t begin = 0;
    try {
        for (;;) {
            const size_t newline = stream.raw.find('\n', begin);
            if (newline == std::string::npos) {
                break;
            }
            handle_line_guarded(stream, stream.raw.substr(begin, newline - begin + 1));
            begin = newline + 1;
        }
    } catch (...) {
        // substr 本身分配失败：丢掉已经处理过的前缀，剩下的原始字节原样输出。
        if (begin > 0) {
            stream.raw.erase(0, begin);
        }
        mark_broken(stream);
        return;
    }
    if (begin > 0) {
        stream.raw.erase(0, begin);
    }

    if (final && !stream.raw.empty()) {
        handle_line_guarded(stream, stream.raw);
        stream.raw.clear();
    }
}

// ---------------------------------------------------------------------------
// fd 识别
// ---------------------------------------------------------------------------

// maps 与 smaps 是同一族 /proc VMA 视图，处理方式不同：
//   - maps：每行一个 VMA，只做行过滤；
//   - smaps：每个 VMA 后跟缩进明细，头行被隐藏时明细也要一起吞掉。
enum class MapsKind { kNone, kMaps, kSmaps };

MapsKind maps_kind_of_path(const char *path) {
    static constexpr char kProcPrefix[] = "/proc/";
    if (path == nullptr || strncmp(path, kProcPrefix, sizeof(kProcPrefix) - 1) != 0) {
        return MapsKind::kNone;
    }
    const char *base = strrchr(path, '/');
    if (base == nullptr) {
        return MapsKind::kNone;
    }
    ++base;
    if (strcmp(base, "maps") == 0) {
        return MapsKind::kMaps;
    }
    if (strcmp(base, "smaps") == 0) {
        return MapsKind::kSmaps;
    }
    return MapsKind::kNone;
}

// 该路径是否指向“本进程”。maps 的路径有这几种合法形态：
//   /proc/self/maps            /proc/thread-self/maps
//   /proc/<pid>/maps           /proc/<pid>/task/<tid>/maps
//   /proc/self/task/<tid>/maps
bool path_is_self(const char *path) {
    static constexpr char kProcPrefix[] = "/proc/";
    if (path == nullptr || strncmp(path, kProcPrefix, sizeof(kProcPrefix) - 1) != 0) {
        return false;
    }
    const char *begin = path + sizeof(kProcPrefix) - 1;

    char pid_text[16];
    const int written = snprintf(pid_text, sizeof(pid_text), "%d", getpid());
    if (written <= 0) {
        return false;
    }
    const size_t pid_length = static_cast<size_t>(written);

    if (strncmp(begin, "self", 4) == 0) {
        const char next = begin[4];
        return next == '/' || next == '\0';
    }
    if (strncmp(begin, "thread-self", 11) == 0) {
        const char next = begin[11];
        return next == '/' || next == '\0';
    }
    if (strncmp(begin, pid_text, pid_length) == 0) {
        const char next = begin[pid_length];
        return next == '/' || next == '\0';
    }
    return false;
}

// 只改写本进程的 maps：改写别的进程的视图既帮不上自己的隐蔽性，又会让扫描器解析
// 另一进程的内存布局直接失败。
MapsKind classify_fd(int fd) {
    char link_path[64];
    snprintf(link_path, sizeof(link_path), "/proc/self/fd/%d", fd);

    char target[PATH_MAX];
    // 用原始 syscall，绕开 io 模块可能安装的 readlink 路径重定向。
    const long length =
        syscall(__NR_readlinkat, AT_FDCWD, link_path, target, sizeof(target) - 1);
    if (length <= 0) {
        return MapsKind::kNone;
    }
    target[length] = '\0';
    const MapsKind kind = maps_kind_of_path(target);
    if (kind == MapsKind::kNone || !path_is_self(target)) {
        return MapsKind::kNone;
    }
    return kind;
}

// ---------------------------------------------------------------------------
// 流管理
// ---------------------------------------------------------------------------

bool tracked_fd(int fd) {
    return g_streams != nullptr && fd >= 0 && fd < g_fd_capacity;
}

void release_stream(int fd) {
    if (!tracked_fd(fd)) {
        return;
    }
    if (g_streams[fd].load(std::memory_order_acquire) == nullptr) {
        return;  // 热路径：绝大多数 fd 从未被 read 过或已被清理
    }

    MapsStream *doomed = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        MapsStream *stream = g_streams[fd].load(std::memory_order_relaxed);
        if (stream != nullptr) {
            g_streams[fd].store(nullptr, std::memory_order_release);
            if (stream != kIgnored) {
                doomed = stream;
            }
        }
    }
    // delete 放到锁外：MapsStream 里的 std::string 缓冲可能很大，释放时 Scudo 可能
    // madvise/munmap，那会去抢 mmap_lock；持着 g_mutex 抢 mmap_lock 就是锁序反转。
    delete doomed;
}

void reset_stream(int fd) {
    if (!tracked_fd(fd)) {
        return;
    }
    MapsStream *stream = g_streams[fd].load(std::memory_order_acquire);
    if (stream == nullptr || stream == kIgnored) {
        return;
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    stream = g_streams[fd].load(std::memory_order_relaxed);
    if (stream != nullptr && stream != kIgnored) {
        stream->raw.clear();
        stream->out.clear();
        stream->eof = false;
        stream->suppress_details = false;
    }
}

MapsStream *lookup_stream(int fd) {
    if (!g_installed.load(std::memory_order_acquire) || !tracked_fd(fd)) {
        return nullptr;
    }

    MapsStream *stream = g_streams[fd].load(std::memory_order_acquire);
    if (stream == kIgnored) {
        return nullptr;
    }
    if (stream != nullptr) {
        return stream;
    }

    // 分类过程刻意不取任何锁：ART 的 CMC GC 会在持 mmap_write_lock 的情况下处理
    // userfaultfd 缺页，而缺页处理会 read(uffd_fd) 走到这里。若这里要等一把正被
    // “读 /proc/self/maps（需要 mmap_read_lock）”的线程持有的全局锁，就是锁序反转。
    // classify_fd 用的是裸 readlinkat，本身不需要 mmap_lock。
    const MapsKind kind = classify_fd(fd);
    if (kind == MapsKind::kNone) {
        if (g_cache_negative.load(std::memory_order_acquire)) {
            MapsStream *expected = nullptr;
            g_streams[fd].compare_exchange_strong(expected, kIgnored,
                                                  std::memory_order_release,
                                                  std::memory_order_acquire);
        }
        return nullptr;
    }

    MapsStream *fresh = new (std::nothrow) MapsStream();
    if (fresh == nullptr) {
        return nullptr;
    }
    fresh->smaps = (kind == MapsKind::kSmaps);
    MapsStream *expected = nullptr;
    if (!g_streams[fd].compare_exchange_strong(expected, fresh,
                                               std::memory_order_release,
                                               std::memory_order_acquire)) {
        // 别的线程同时发布了状态：以它为准。
        delete fresh;
        stream = expected;
    } else {
        stream = fresh;
    }
    return stream == kIgnored ? nullptr : stream;
}

// ---------------------------------------------------------------------------
// Hook 本体
// ---------------------------------------------------------------------------

// 非 maps fd 的透传：先读内核，再交给观察者。maps / smaps 的转换路径内部调用
// 原 read 时不经过它。
ssize_t passthrough_read(int fd, void *buf, size_t count) {
    ReadFn real = real_read();
    const ssize_t n = real != nullptr ? real(fd, buf, count)
                                     : static_cast<ssize_t>(syscall(__NR_read, fd, buf, count));
    if (n > 0) {
        const Hide::ReadSink sink = g_read_sink.load(std::memory_order_acquire);
        if (sink != nullptr) {
            sink(fd, buf, static_cast<size_t>(n));
        }
    }
    return n;
}

ssize_t hooked_read(int fd, void *buf, size_t count) {
    ReadFn real = real_read();
    if (real == nullptr) {
        return static_cast<ssize_t>(syscall(__NR_read, fd, buf, count));
    }

    if (buf == nullptr || count == 0) {
        return passthrough_read(fd, buf, count);
    }

    // 快路径：既没有行过滤器、没有 read 观察者，这个 fd 上也没有转换状态时，
    // 转换结果与原文完全相同，直接把 read 交给内核。
    if (g_line_filter.load(std::memory_order_acquire) == nullptr &&
        g_read_sink.load(std::memory_order_acquire) == nullptr &&
        (g_streams == nullptr || fd < 0 || fd >= g_fd_capacity ||
         g_streams[fd].load(std::memory_order_acquire) == nullptr)) {
        return passthrough_read(fd, buf, count);
    }

    MapsStream *stream = lookup_stream(fd);
    if (stream == nullptr) {
        return passthrough_read(fd, buf, count);
    }

    // lookup_stream() 返回的是裸指针，取到它之后、进入 g_mutex 之前，别的线程可能已经
    // close(fd) 并经由 release_stream() 把它 delete 掉。因此所有对 stream 的解引用都
    // 必须在锁内、并先重新确认槽位仍然是它。
    //
    // fd 号会被复用，而 dup2/dup3、close_range、裸 syscall(SYS_close) 关闭 fd 时不会
    // 经过 close hook，release_stream() 就不会清表。此时 g_streams[fd] 里还留着上一次
    // maps 的 MapsStream，fd 被复用成普通文件后，这里会把残留的 maps 文本当成文件内容
    // 返回，直接把上层数据搞坏。所以每次命中缓存的 maps 流都重新确认一次。
    const MapsKind current_kind = classify_fd(fd);
    const MapsKind stream_kind = stream->smaps ? MapsKind::kSmaps : MapsKind::kMaps;
    if (current_kind != stream_kind) {
        // 无锁清槽：这条路径在 userfaultfd 缺页处理（持 mmap_write_lock）里也会走到，
        // 绝不能在这里取 g_mutex。对象不 delete 只遗弃。
        MapsStream *expected = stream;
        g_streams[fd].compare_exchange_strong(expected, nullptr,
                                              std::memory_order_release,
                                              std::memory_order_acquire);
        return passthrough_read(fd, buf, count);
    }

    char chunk[kReadChunk];
    for (;;) {
        // 纯偏移查询，不涉及 mmap_lock，可以放在锁外。
        const long kernel_offset = syscall(__NR_lseek, fd, 0, SEEK_CUR);

        // ---- 锁内：只判断状态 / 吐缓冲，绝不发任何可能阻塞的系统调用 ----
        bool recycled = false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (g_streams[fd].load(std::memory_order_relaxed) != stream) {
                recycled = true;
            } else {
                // fd 复用的第二种形式：fd 号又被打开成另一份 maps，残留流却已经 EOF。
                // 新 open 的内核偏移是 0，与残留流的累计位置不一致就丢弃旧状态。
                if (kernel_offset >= 0) {
                    const size_t position = static_cast<size_t>(kernel_offset);
                    if (!stream->position_valid || stream->kernel_position != position) {
                        stream->raw.clear();
                        stream->out.clear();
                        stream->eof = false;
                        stream->suppress_details = false;
                        stream->kernel_position = position;
                        stream->position_valid = true;
                    }
                }

                if (!stream->out.empty()) {
                    const size_t length = std::min(count, stream->out.size());
                    memcpy(buf, stream->out.data(), length);
                    // erase 只是腾空间，失败也不影响已经拷出去的字节。
                    try {
                        stream->out.erase(0, length);
                    } catch (...) {
                        stream->out.clear();
                    }
                    return static_cast<ssize_t>(length);
                }
                if (stream->eof) {
                    return 0;
                }
            }
        }
        if (recycled) {
            // 流已被 close()/release_stream() 回收：透传，且不能在锁内做这个 read。
            return passthrough_read(fd, buf, count);
        }

        // ---- 锁外：向内核要数据 ----
        // 绝不能持着 g_mutex 发这个 read：读 /proc/self/maps 需要 mmap_read_lock，而
        // ART 的 CMC GC 会在持 mmap_write_lock 时处理 userfaultfd 缺页，缺页处理又会
        // read(uffd_fd) 进入本 hook，形成锁序反转。
        const ssize_t read_bytes = real(fd, chunk, sizeof(chunk));
        if (read_bytes < 0) {
            return read_bytes;
        }

        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_streams[fd].load(std::memory_order_relaxed) != stream) {
            // 读内核期间该 fd 已被 close / 复用：不能再解引用 stream，但 chunk 里这段
            // 字节是从内核读到的有效数据，必须原样交给调用方。
            //
            // 绝不能在这里返回 0：对 read(2) 来说 0 就是 EOF，调用方会把“只读了一半的
            // /proc/self/maps”当成完整文件。
            if (read_bytes > 0) {
                const size_t length =
                    static_cast<size_t>(read_bytes) < count ? static_cast<size_t>(read_bytes)
                                                            : count;
                memcpy(buf, chunk, length);
                return static_cast<ssize_t>(length);
            }
            return read_bytes;
        }
        if (read_bytes == 0) {
            try {
                process_lines(*stream, true);
            } catch (...) {
                mark_broken(*stream);
            }
            stream->eof = true;
            continue;
        }

        stream->kernel_position += static_cast<size_t>(read_bytes);
        try {
            stream->raw.append(chunk, static_cast<size_t>(read_bytes));
            process_lines(*stream, false);
        } catch (...) {
            // 分配失败。绝不能让异常穿过 libc 的 read：调用方按 C 语义调用它。
            // raw 是更早读到的字节，chunk 是这次读到的，二者拼起来才是完整的原始流。
            mark_broken(*stream);
            try {
                stream->out += stream->raw;
                stream->out.append(chunk, static_cast<size_t>(read_bytes));
            } catch (...) {
                // 连这点缓冲都放不下：只能丢弃，broken 状态保证后续读全部透传。
            }
            stream->raw.clear();
        }
    }
}

int hooked_close(int fd) {
    CloseFn real = real_close();
    const Hide::FdCloseSink sink = g_fd_close_sink.load(std::memory_order_acquire);
    if (sink != nullptr) {
        sink(fd);
    }
    if (real == nullptr) {
        return static_cast<int>(syscall(__NR_close, fd));
    }
    release_stream(fd);
    return real(fd);
}

off_t hooked_lseek(int fd, off_t offset, int whence) {
    LseekFn real = real_lseek();
    if (real == nullptr) {
        return static_cast<off_t>(syscall(__NR_lseek, fd, offset, whence));
    }
    const off_t result = real(fd, offset, whence);
    if (result != static_cast<off_t>(-1)) {
        reset_stream(fd);
    }
    return result;
}

// ---------------------------------------------------------------------------
// 自检：hook 之后的 maps 视图里，不允许出现原始视图里没有的区间
// ---------------------------------------------------------------------------

// 取出一行 maps 的 "start-end" 文本。解析失败返回 false。
bool line_range_token(const std::string &line, std::string &token) {
    const size_t dash = line.find('-');
    if (dash == std::string::npos || dash == 0) {
        return false;
    }
    // 内核输出的是小写，但这里大小写都认：自检一次误判就会报出假的不一致。
    size_t end = dash + 1;
    while (end < line.size()) {
        const char c = line[end];
        if (!is_hex_digit(c) && !(c >= 'A' && c <= 'F')) {
            break;
        }
        ++end;
    }
    if (end == dash + 1) {
        return false;
    }
    token.assign(line, 0, end);
    return true;
}

bool read_all_from(int fd, bool hooked, std::string &out) {
    char buffer[kReadChunk];
    // 自检读取自身要有上限：/proc/self/maps 正常在几百 KB 以内，8 MiB 足够。
    constexpr size_t kMaxBytes = 8u << 20;
    for (;;) {
        const ssize_t n =
            hooked ? hooked_read(fd, buffer, sizeof(buffer))
                   : static_cast<ssize_t>(syscall(__NR_read, fd, buffer, sizeof(buffer)));
        if (n < 0) {
            return false;
        }
        if (n == 0) {
            return true;
        }
        out.append(buffer, static_cast<size_t>(n));
        if (out.size() > kMaxBytes) {
            return false;
        }
    }
}

// 把一段 maps 文本里每一行的 "start-end" 收集起来。
void collect_range_tokens(const std::string &text, std::vector<std::string> &tokens) {
    for (size_t begin = 0;;) {
        const size_t newline = text.find('\n', begin);
        const size_t end = newline == std::string::npos ? text.size() : newline;
        if (end > begin) {
            std::string token;
            if (line_range_token(text.substr(begin, end - begin), token)) {
                tokens.push_back(std::move(token));
            }
        }
        if (newline == std::string::npos) {
            break;
        }
        begin = newline + 1;
    }
}

// 打开一次 /proc/self/maps 并读全。hooked 为 true 时走 hook 之后的 read（也就是
// 真正交给扫描器的那个视图）。
//
// 一律用裸 openat / close：自检本身不能再被自己的 hook 干扰，也不能在 fd 表里留下
// 残留（hooked 那条要手动 release_stream）。
bool read_maps_snapshot(bool hooked, std::string &out) {
    const int fd = static_cast<int>(
        syscall(__NR_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC));
    if (fd < 0) {
        return false;
    }
    const bool ok = read_all_from(fd, hooked, out);
    if (hooked) {
        release_stream(fd);
    }
    syscall(__NR_close, fd);
    return ok;
}

// 不变量：hook 之后出现的每一条区间，必须原封不动地存在于内核的原始视图里。
// 被过滤器隐藏的区间可以“缺席”，但不允许凭空多出一段：扫描器拿到假区间后按
// [start,end) 去读 /proc/pid/mem 会读到自己从没见过的地址。
//
// maps 是活的视图：两次读取之间进程随时可能 mmap/munmap，因此取三份快照 ——
// 原始、hook 后、再原始 —— 只在“两份原始快照里都没有”时才判定为凭空多出。
bool verify_map_view_impl() {
    if (!g_installed.load(std::memory_order_acquire) ||
        Hook::slot_get(g_read) == nullptr) {
        return true;
    }
    std::string raw_before;
    std::string hook_view;
    std::string raw_after;
    if (!read_maps_snapshot(false, raw_before)) {
        // 打不开 / 读失败不算失败：避免因为 fd 耗尽之类的环境限制报出假的不一致。
        LOGW("map hider: self-check could not read /proc/self/maps; skipped");
        return true;
    }
    if (!read_maps_snapshot(true, hook_view)) {
        LOGE("map hider: self-check could not read maps through the hook");
        return false;
    }
    if (!read_maps_snapshot(false, raw_after)) {
        LOGW("map hider: self-check could not re-read /proc/self/maps; skipped");
        return true;
    }

    if (hook_view.empty()) {
        LOGE("map hider: self-check got an empty maps view through the hook");
        return false;
    }
    if (raw_before.empty() && raw_after.empty()) {
        LOGE("map hider: self-check got empty raw maps");
        return false;
    }

    std::vector<std::string> raw_tokens;
    collect_range_tokens(raw_before, raw_tokens);
    collect_range_tokens(raw_after, raw_tokens);

    std::vector<std::string> hook_tokens;
    collect_range_tokens(hook_view, hook_tokens);

    size_t checked = 0;
    size_t fabricated = 0;
    std::string sample;
    for (const std::string &token : hook_tokens) {
        ++checked;
        if (std::find(raw_tokens.begin(), raw_tokens.end(), token) == raw_tokens.end()) {
            ++fabricated;
            if (sample.empty()) {
                sample = token;
            }
        }
    }

    if (fabricated != 0) {
        LOGE("map hider: self-check found %zu fabricated range(s) out of %zu "
             "(first=%s); memory view is inconsistent",
             fabricated, checked, sample.c_str());
        return false;
    }
    LOGI("map hider: self-check ok (%zu ranges, %zu raw)", checked, raw_tokens.size());
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// 安装与对外接口
// ---------------------------------------------------------------------------

int Hide::install_map_hider() {
    std::lock_guard<std::mutex> install_lock(g_install_mutex);
    if (g_installed.load(std::memory_order_acquire)) {
        LOGI("map hider already installed");
        return 0;
    }

    g_streams = new (std::nothrow) std::atomic<MapsStream *>[kMaxTrackedFd]();
    if (g_streams == nullptr) {
        LOGE("map hider: unable to allocate fd table");
        return 0;
    }
    g_fd_capacity = kMaxTrackedFd;
    for (int i = 0; i < g_fd_capacity; ++i) {
        g_streams[i].store(nullptr, std::memory_order_relaxed);
    }

    Hook::Installer installer("libc.so");
    if (!installer.valid()) {
        return 0;
    }

    // read 是核心：没有它就没有 maps 视图改写。
    if (!installer.hook("read", reinterpret_cast<dobby_dummy_func_t>(&hooked_read),
                        g_read)) {
        LOGE("map hider: unable to hook read; maps stays unfiltered");
        return 0;
    }

    // close / lseek 只是用来维护 fd 缓存，装不上不致命。
    if (installer.hook("close", reinterpret_cast<dobby_dummy_func_t>(&hooked_close),
                       g_close)) {
        g_cache_negative.store(true, std::memory_order_release);
    } else {
        LOGW("map hider: close hook unavailable; every read will be classified");
    }

    if (!installer.hook("lseek", reinterpret_cast<dobby_dummy_func_t>(&hooked_lseek),
                        g_lseek)) {
        LOGW("map hider: lseek hook unavailable; re-read after lseek may be stale");
    }

    g_installed.store(true, std::memory_order_release);
    LOGI("map hider installed: %zu hooks", installer.installed());

    // 装完立刻自检一次：视图里不允许出现原始视图里没有的区间。没有可以降级到的
    // 状态，失败只报错。
    if (!verify_map_view_impl()) {
        LOGE("map hider: self-check failed; memory view is inconsistent");
    }
    return static_cast<int>(installer.installed());
}

bool Hide::verify_map_view() {
    // 自检会拼出整份 maps 文本，分配失败是现实可能。异常绝不能跨出去（调用方是
    // JNI 与 link 的 C 接口），而 OOM 本身也不该被当成“视图不一致”。
    try {
        return verify_map_view_impl();
    } catch (...) {
        LOGW("map hider: self-check aborted (allocation failure); skipped");
        return true;
    }
}

void Hide::set_maps_line_filter(MapsLineFilter filter) {
    g_line_filter.store(filter, std::memory_order_release);
}

void Hide::set_read_sink(ReadSink sink) {
    g_read_sink.store(sink, std::memory_order_release);
}

void Hide::set_fd_close_sink(FdCloseSink sink) {
    g_fd_close_sink.store(sink, std::memory_order_release);
}

bool Hide::has_map_read_hook() {
    return Hook::slot_get(g_read) != nullptr;
}

bool Hide::has_fd_close_hook() {
    return Hook::slot_get(g_close) != nullptr;
}

}  // namespace box
