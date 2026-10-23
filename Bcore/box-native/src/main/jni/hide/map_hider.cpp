#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "map_hider.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include <fcntl.h>
#include <limits.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "hook/hook_slot.h"
#include "hook/libc/libc_hook.h"
#include "log.h"

namespace box::hide {
namespace {

// ---------------------------------------------------------------------------
// 常量
// ---------------------------------------------------------------------------

// 只跟踪 [0, kMaxTrackedFd) 范围内的 fd。maps 的 fd 不会很大；
// 超出范围的 fd 直接透传，避免为每个进程都维护一张巨大的表。
constexpr int kMaxTrackedFd = 1 << 15;

// 每次向内核读取的字节数。合并必须在“完整行”上做，跨 read 的半行会被缓冲，
// 因此这里读多、缓冲一点是正常的。
constexpr size_t kReadChunk = 4096;

using ReadFn = ssize_t (*)(int, void *, size_t);
using CloseFn = int (*)(int);
using LseekFn = off_t (*)(int, off_t, int);

// ---------------------------------------------------------------------------
// maps 行解析
// ---------------------------------------------------------------------------

// maps 一行的布局（path 之前的部分是定长字段，path 是剩余全部内容）：
//
//   773ec00000-773f3e3000 r-xp 00200000 fe:25 85   /apex/.../libart.so
//   \______ start _____/  \_end_/ perms  offset  dev inode  path
//
// prefix/suffix 用来在合并时只改写 end 字段：
//   prefix = "773ec00000-"
//   suffix = " r-xp 00200000 fe:25 85   /apex/.../libart.so\n"
struct MapEntry {
    uint64_t start = 0;
    uint64_t end = 0;
    uint64_t offset = 0;
    uint64_t inode = 0;
    std::string perms;
    std::string dev;
    std::string path;
    std::string prefix;
    std::string suffix;
};

// 一个被识别为 maps 的 fd 对应一个转换流。
struct MapsStream {
    std::string raw;    // 已从内核读到、还没凑成完整行的字节
    std::string out;    // 已转换好、等待返回给调用方的字节
    bool eof = false;
    bool has_pending = false;
    // 我们已经从这个 fd 向内核读了多少字节（即内核 fd 偏移应有的值）。
    // 用来识别 fd 号被复用：新 open 的 fd 偏移是 0，而残留流已经读过很多，
    // 靠这个差值就能发现并丢弃旧状态。
    size_t kernel_position = 0;
    bool position_valid = false;
    MapEntry pending;   // 正在累积、尚未输出的合并条目

    // smaps：结构与 maps 不同（每个 VMA 头后面跟多行明细），因此不做合并，
    // 只在行级别应用过滤器。
    bool smaps = false;
    // 当前 smaps 记录（VMA 头 + 明细）已被过滤器整体隐藏，明细行也要一并丢弃。
    bool suppress_details = false;
};

// "这个 fd 不是 maps" 的缓存标记。用一个静态变量的地址做哨兵，绝不解引用。
int g_ignored_marker;
MapsStream *const kIgnored = reinterpret_cast<MapsStream *>(&g_ignored_marker);

// ---------------------------------------------------------------------------
// 全局状态
// ---------------------------------------------------------------------------

// 保护 fd 表与所有 MapsStream 的内容。只有第一次遇到某个 fd，以及真正读取
// maps 时才需要拿这把锁；普通 fd 走了缓存，热路径上没有锁。
std::mutex g_mutex;

// 安装互斥：与 g_mutex 分开，避免安装 hook 时触发的 read（Dobby 内部）
// 递归进入 g_mutex 造成死锁。
std::mutex g_install_mutex;

std::unique_ptr<std::atomic<MapsStream *>[]> g_streams;
int g_fd_capacity = 0;

std::atomic<bool> g_installed{false};
std::atomic<bool> g_enabled{true};
// 只有 close hook 装上以后，才能安全地缓存“某 fd 不是 maps”的结论：
// fd 关闭后会被复用，若缓存不失效，复用到 maps 的 fd 会被漏掉。
std::atomic<bool> g_cache_negative{false};

box::hook::HookSlot<ReadFn> g_read;
box::hook::HookSlot<CloseFn> g_close;
box::hook::HookSlot<LseekFn> g_lseek;

// maps / smaps 行过滤器：由其它模块（crc）注册，热路径上只读。
std::atomic<MapsLineFilter> g_line_filter{nullptr};

// 非 maps fd 的 read 完成后的观察者（crc 用它在数据返回给调用方之前，
// 把 /proc/<pid>/mem 的读取还原成磁盘镜像）。
std::atomic<ReadSink> g_read_sink{nullptr};

// fd 即将被 close 时的观察者（crc 用来让 fd 分类缓存失效）。
std::atomic<FdCloseSink> g_fd_close_sink{nullptr};

// ---------------------------------------------------------------------------
// 解析与合并
// ---------------------------------------------------------------------------

inline bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

inline bool is_perm_char(char c) {
    return c == 'r' || c == 'w' || c == 'x' || c == 'p' || c == 's' || c == '-';
}

bool parse_hex(const std::string &text, size_t &pos, uint64_t &value) {
    const size_t begin = pos;
    uint64_t result = 0;
    while (pos < text.size() && is_hex_digit(text[pos])) {
        const char c = text[pos];
        const uint64_t digit =
            static_cast<uint64_t>(c <= '9' ? c - '0' : (c - 'a') + 10);
        result = (result << 4) | digit;
        ++pos;
    }
    if (pos == begin) {
        return false;
    }
    value = result;
    return true;
}

bool parse_map_entry(const std::string &line, MapEntry &entry) {
    size_t pos = 0;

    uint64_t start = 0;
    uint64_t end = 0;
    if (!parse_hex(line, pos, start)) {
        return false;
    }
    if (pos >= line.size() || line[pos] != '-') {
        return false;
    }
    ++pos;

    const size_t end_field_begin = pos;
    if (!parse_hex(line, pos, end)) {
        return false;
    }
    const size_t end_field_end = pos;
    if (end <= start) {
        return false;
    }
    if (pos + 1 >= line.size() || line[pos] != ' ') {
        return false;
    }
    ++pos;

    // permissions：固定 4 个字符，例如 "r-xp" / "rw-p" / "---p"。
    std::string perms = line.substr(pos, 4);
    if (perms.size() != 4) {
        return false;
    }
    for (char c : perms) {
        if (!is_perm_char(c)) {
            return false;
        }
    }
    pos += 4;
    if (pos >= line.size() || line[pos] != ' ') {
        return false;
    }
    ++pos;

    uint64_t offset = 0;
    if (!parse_hex(line, pos, offset)) {
        return false;
    }
    if (pos >= line.size() || line[pos] != ' ') {
        return false;
    }
    ++pos;

    // dev：形如 "fe:25"。
    const size_t dev_begin = pos;
    while (pos < line.size() && line[pos] != ' ') {
        ++pos;
    }
    if (pos == dev_begin || pos >= line.size()) {
        return false;
    }
    std::string dev = line.substr(dev_begin, pos - dev_begin);
    const size_t colon = dev.find(':');
    if (colon == std::string::npos || colon == 0 || colon + 1 == dev.size()) {
        return false;
    }
    ++pos;  // 跳过空格

    // inode：十进制。
    const size_t inode_begin = pos;
    uint64_t inode = 0;
    while (pos < line.size() && line[pos] >= '0' && line[pos] <= '9') {
        inode = inode * 10 + static_cast<uint64_t>(line[pos] - '0');
        ++pos;
    }
    if (pos == inode_begin) {
        return false;
    }

    // 剩下的全部内容（去掉行尾换行）就是 path；空 path 代表匿名映射。
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) {
        ++pos;
    }
    size_t path_end = line.size();
    while (path_end > pos &&
           (line[path_end - 1] == '\n' || line[path_end - 1] == '\r')) {
        --path_end;
    }

    entry.start = start;
    entry.end = end;
    entry.offset = offset;
    entry.inode = inode;
    entry.perms = std::move(perms);
    entry.dev = std::move(dev);
    entry.path = line.substr(pos, path_end - pos);
    entry.prefix = line.substr(0, end_field_begin);
    entry.suffix = line.substr(end_field_end);
    return true;
}

std::string format_address(uint64_t value) {
    char buffer[24];
    snprintf(buffer, sizeof(buffer), "%" PRIx64, value);
    return std::string(buffer);
}

// 只有“地址连续 + 文件偏移也连续 + 同 path/权限/设备/inode”的相邻行才合并。
// 这正是内核原本一个 VMA 被 hook 拆开后留下的碎片特征；真实存在于不同段的
// 映射不会同时满足这两条连续性，因此不会误合并。
bool can_merge(const MapEntry &previous, const MapEntry &next) {
    if (previous.path.empty() || previous.path[0] != '/') {
        return false;
    }
    if (previous.inode == 0) {
        return false;
    }
    if (previous.path != next.path || previous.perms != next.perms ||
        previous.dev != next.dev || previous.inode != next.inode) {
        return false;
    }
    if (next.start != previous.end) {
        return false;
    }
    return next.offset == previous.offset + (previous.end - previous.start);
}

void flush_pending(MapsStream &stream) {
    if (!stream.has_pending) {
        return;
    }
    stream.out += stream.pending.prefix;
    stream.out += format_address(stream.pending.end);
    stream.out += stream.pending.suffix;
    stream.has_pending = false;
}

// smaps 的明细行（Size:/Rss:/VmFlags: ...）不带缩进，只有 VMA 头行以
// “十六进制地址-十六进制地址”开头，据此区分。
bool looks_like_vma_header(const std::string &line) {
    size_t pos = 0;
    uint64_t value = 0;
    return parse_hex(line, pos, value) && pos < line.size() && line[pos] == '-';
}

// smaps：每个 VMA 头一行，后面跟若干明细行。过滤器只能隐藏整条记录，
// 因此头行被清空后，需要把紧随其后的明细行一起吞掉，直到下一个头行。
void handle_smaps_line(MapsStream &stream, const std::string &line) {
    if (!looks_like_vma_header(line)) {
        if (!stream.suppress_details) {
            stream.out += line;
        }
        return;
    }

    std::string filtered = line;
    MapsLineFilter filter = g_line_filter.load(std::memory_order_acquire);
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

    // 先过一遍可选过滤器：允许其它模块隐藏或改写某一行。改写后的行仍走下面的
    // 解析 / 合并逻辑，因此隐藏 libc 行不会打断相邻条目的合并。
    std::string line = raw_line;
    MapsLineFilter filter = g_line_filter.load(std::memory_order_acquire);
    if (filter != nullptr && filter(line) && line.empty()) {
        return;
    }

    MapEntry entry;
    if (!parse_map_entry(line, entry) || entry.path.empty() ||
        entry.path[0] != '/') {
        // 匿名映射、[vvar]、heap 等：先结束当前合并，再原样输出。
        flush_pending(stream);
        stream.out += line;
        return;
    }

    if (stream.has_pending && can_merge(stream.pending, entry)) {
        // 同一个模块的下一块碎片：只把合并条目的结束地址往后推。
        stream.pending.end = entry.end;
        return;
    }

    // 上一个合并条目已经结束，输出它，再开始累积新的。
    flush_pending(stream);
    stream.pending = std::move(entry);
    stream.has_pending = true;
}

// final=false：只处理完整行，行尾半行留在 raw 里等下次 read。
// final=true ：把残留内容当成最后一行处理，并输出所有 pending。
void process_lines(MapsStream &stream, bool final) {
    size_t begin = 0;
    for (;;) {
        const size_t newline = stream.raw.find('\n', begin);
        if (newline == std::string::npos) {
            break;
        }
        handle_line(stream, stream.raw.substr(begin, newline - begin + 1));
        begin = newline + 1;
    }
    if (begin > 0) {
        stream.raw.erase(0, begin);
    }

    if (final) {
        if (!stream.raw.empty()) {
            handle_line(stream, stream.raw);
            stream.raw.clear();
        }
        flush_pending(stream);
    }
}

// ---------------------------------------------------------------------------
// fd 识别
// ---------------------------------------------------------------------------

// maps 与 smaps 是同一族 /proc VMA 视图，处理方式不同：
//   - maps：head + 每行一个 VMA，可合并碎片；
//   - smaps：head + 每个 VMA 后跟缩进明细，只做行级过滤，不合并。
enum class MapsKind { kNone, kMaps, kSmaps };

MapsKind maps_kind_of_path(const char *path) {
    static constexpr char kProcPrefix[] = "/proc/";
    if (path == nullptr ||
        strncmp(path, kProcPrefix, sizeof(kProcPrefix) - 1) != 0) {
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
    return maps_kind_of_path(target);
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
    // madvise/munmap，那会去抢 mmap_lock；持着 g_mutex 抢 mmap_lock 就是锁序反转的
    // 另一半。槽位已在锁内清空，晚到的读者只会在锁内核对槽位后返回，不会解引用它。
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
        stream->has_pending = false;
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
    // userfaultfd 缺页，而缺页处理会 read(uffd_fd) 走到这里。如果这里要等一把正被
    // “读 /proc/self/maps（读 maps 需要 mmap_read_lock）”的线程持有的全局锁，就是
    // 经典的锁序反转：读 maps 者持锁等 mmap_read_lock，缺页者持 mmap_write_lock 等锁，
    // 双方互等。后果就是 ART 的 uffd 操作超时
    // （logcat: userfaultfd: MOVE ioctl seems unsupported: Connection timed out），
    // 之后 uffd 托管页再被访问即 SIGBUS(BUS_ADRERR)。
    // classify_fd 用的是裸 readlinkat 系统调用，本身不需要 mmap_lock，可安全无锁调用。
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

// 非 maps fd 的透传：先读内核，再交给观察者。只有这里会触发 read sink，
// maps/smaps 的转换路径内部调用 real() 时不经过它。
ssize_t passthrough_read(int fd, void *buf, size_t count) {
    ReadFn real = g_read.get();
    const ssize_t n = real != nullptr ? real(fd, buf, count)
                                     : static_cast<ssize_t>(syscall(__NR_read, fd, buf, count));
    if (n > 0) {
        const ReadSink sink = g_read_sink.load(std::memory_order_acquire);
        if (sink != nullptr) {
            sink(fd, buf, static_cast<size_t>(n));
        }
    }
    return n;
}

ssize_t hooked_read(int fd, void *buf, size_t count) {
    ReadFn real = g_read.get();
    if (real == nullptr) {
        return static_cast<ssize_t>(syscall(__NR_read, fd, buf, count));
    }

    if (buf == nullptr || count == 0 ||
        !g_enabled.load(std::memory_order_relaxed)) {
        return passthrough_read(fd, buf, count);
    }

    MapsStream *stream = lookup_stream(fd);
    if (stream == nullptr) {
        return passthrough_read(fd, buf, count);
    }

    // lookup_stream() 返回的是裸指针，取到它之后、进入 g_mutex 之前，别的线程可能已经
    // close(fd) 并经由 release_stream() 把它 delete 掉（fd 复用场景）。因此所有对
    // stream 的解引用都必须在锁内、并先重新确认槽位仍然是它，否则就是 use-after-free：
    // 之后解引用/释放它的 std::string 堆缓冲会在下一次 free 时被 Scudo 判成
    // "invalid chunk state when deallocating address"。
    //
    // fd 号会被复用，而 dup2/dup3、close_range、裸 syscall(SYS_close) 关闭 fd 时不会
    // 经过 close hook，release_stream() 就不会清表。此时 g_streams[fd] 里还留着上一次
    // maps 的 MapsStream，fd 被复用成普通文件（典型是 Unity 的 APK/zip fd）后，这里会把
    // 残留的 maps 文本（或已 EOF 的 0 字节）当成文件内容返回，直接把上层数据搞坏 ——
    // 表现就是 Unity: Inflate Error: invalid code lengths set。所以每次命中缓存的 maps
    // 流都重新确认一次 fd 还是同一种映射文件；不是就清表并透传。这个确认是系统调用，
    // 必须在锁外做。
    const MapsKind current_kind = classify_fd(fd);
    const MapsKind stream_kind =
        stream->smaps ? MapsKind::kSmaps : MapsKind::kMaps;
    if (current_kind != stream_kind) {
        // 无锁清槽：这条路径在 userfaultfd 缺页处理（持 mmap_write_lock）里也会走到，
        // 绝不能在这里取 g_mutex。对象不 delete 只遗弃：晚到的读者会先在锁内核对槽位、
        // 发现不是自己就返回，不会解引用；这种“fd 被 dup2/close_range/裸 syscall 换掉”
        // 的情况极少，遗留几个几十字节的对象可以接受。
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
                // 新 open 的内核偏移是 0，而残留流累计已读入很多字节，两者不一致就丢弃旧
                // 转换状态重新开始；否则 KittyMemory::getAllMaps 这类调用会读到 0 字节，
                // 表现为 "getAllMaps err couldn't find any map"。
                if (kernel_offset >= 0) {
                    const size_t position = static_cast<size_t>(kernel_offset);
                    if (!stream->position_valid || stream->kernel_position != position) {
                        stream->raw.clear();
                        stream->out.clear();
                        stream->eof = false;
                        stream->has_pending = false;
                        stream->suppress_details = false;
                        stream->kernel_position = position;
                        stream->position_valid = true;
                    }
                }

                if (!stream->out.empty()) {
                    const size_t length = std::min(count, stream->out.size());
                    memcpy(buf, stream->out.data(), length);
                    stream->out.erase(0, length);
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
        // ART 的 CMC GC 会在持 mmap_write_lock 的情况下处理 userfaultfd 缺页，缺页处理
        // 又会 read(uffd_fd) 进入本 hook（lookup_stream 已经不取锁）。若这里持锁等
        // mmap_lock，缺页线程同时持 mmap_write_lock 等 g_mutex，就形成锁序反转：
        // ART 的 uffd 操作超时（userfaultfd: MOVE ioctl ... Connection timed out），
        // 之后 uffd 托管页再被任何线程访问就是 SIGBUS(BUS_ADRERR)。
        const ssize_t read_bytes = real(fd, chunk, sizeof(chunk));
        if (read_bytes < 0) {
            return read_bytes;
        }

        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_streams[fd].load(std::memory_order_relaxed) != stream) {
            // 读内核期间该 fd 已被 close/复用：不能再解引用 stream，这一块数据丢弃。
            return 0;
        }
        if (read_bytes == 0) {
            process_lines(*stream, true);
            stream->eof = true;
            continue;
        }

        stream->kernel_position += static_cast<size_t>(read_bytes);
        stream->raw.append(chunk, static_cast<size_t>(read_bytes));
        process_lines(*stream, false);
    }
}

int hooked_close(int fd) {
    CloseFn real = g_close.get();
    const FdCloseSink sink = g_fd_close_sink.load(std::memory_order_acquire);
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
    LseekFn real = g_lseek.get();
    if (real == nullptr) {
        return static_cast<off_t>(syscall(__NR_lseek, fd, offset, whence));
    }
    const off_t result = real(fd, offset, whence);
    if (result != static_cast<off_t>(-1)) {
        reset_stream(fd);
    }
    return result;
}

}  // namespace

// ---------------------------------------------------------------------------
// 安装
// ---------------------------------------------------------------------------

int install_map_hider() {
    std::lock_guard<std::mutex> install_lock(g_install_mutex);
    if (g_installed.load(std::memory_order_acquire)) {
        LOGI("map hider already installed");
        return 0;
    }

    g_streams.reset(
        new (std::nothrow) std::atomic<MapsStream *>[kMaxTrackedFd]());
    if (g_streams == nullptr) {
        LOGE("map hider: unable to allocate fd table");
        return 0;
    }
    g_fd_capacity = kMaxTrackedFd;
    for (int i = 0; i < g_fd_capacity; ++i) {
        g_streams[i].store(nullptr, std::memory_order_relaxed);
    }

    box::hook::libc::Installer installer("libc.so");
    if (!installer.valid()) {
        return 0;
    }

    // read 是核心：装不上就整个功能失效。
    if (!installer.hook("read", hooked_read, g_read)) {
        LOGE("map hider: unable to hook read; maps merging disabled");
        return 0;
    }

    // close/lseek 只是用来维护 fd 缓存，装不上不致命。
    if (installer.hook("close", hooked_close, g_close)) {
        g_cache_negative.store(true, std::memory_order_release);
    } else {
        LOGW("map hider: close hook unavailable; every read will be classified");
    }

    if (!installer.hook("lseek", hooked_lseek, g_lseek)) {
        LOGW("map hider: lseek hook unavailable; re-read after lseek may be stale");
    }

    g_installed.store(true, std::memory_order_release);
    LOGI("map hider installed: %zu hooks", installer.installed());
    return static_cast<int>(installer.installed());
}

void set_map_hider_enabled(bool enabled) {
    g_enabled.store(enabled, std::memory_order_release);
}

void set_maps_line_filter(MapsLineFilter filter) {
    g_line_filter.store(filter, std::memory_order_release);
}

void set_read_sink(ReadSink sink) {
    g_read_sink.store(sink, std::memory_order_release);
}

void set_fd_close_sink(FdCloseSink sink) {
    g_fd_close_sink.store(sink, std::memory_order_release);
}

bool has_map_read_hook() {
    return g_read.get() != nullptr;
}

bool has_fd_close_hook() {
    return g_close.get() != nullptr;
}

}  // namespace box::hide
