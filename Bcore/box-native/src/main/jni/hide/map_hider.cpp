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
#include <vector>

#include <fcntl.h>
#include <limits.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "hide/hide_policy.h"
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
    // 参与当前合并条目的每一行原文（过滤之后的版本）。只有在合并被策略关掉的
    // 那一瞬间才会用到：那时 pending.end 已经是“末行”的结束地址，按合并形态
    // 写出去就是内核里不存在的一条区间，必须退回逐行原文。
    std::string pending_raw;

    // smaps：结构与 maps 不同（每个 VMA 头后面跟多行明细），因此不做合并，
    // 只在行级别应用过滤器。
    bool smaps = false;
    // 当前 smaps 记录（VMA 头 + 明细）已被过滤器整体隐藏，明细行也要一并丢弃。
    bool suppress_details = false;

    // 转换过程中出过无法恢复的错误（分配失败等）。置位后本流不再做任何改写，
    // 剩余字节原样交给调用方 —— 见 handle_line 的 fail-open 说明。
    bool broken = false;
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
    stream.pending_raw.clear();
}

// 以“逐行原文”的形式交出当前 pending，而不是合并后的形态。
//
// 合并被策略关掉（运行期 native_setHideFeatures 变化）而某条流里还压着 pending
// 时必须走这条路：pending.end 已经是末行的结束地址，pending.prefix 却是首行的前缀
// （起始地址），拼起来正好是内核里不存在的一条区间。退回 pending_raw（参与合并的
// 每一行原文，按读到的顺序）就不会凭空造区间。
void flush_pending_verbatim(MapsStream &stream) {
    if (!stream.has_pending) {
        return;
    }
    stream.out += stream.pending_raw;
    stream.has_pending = false;
    stream.pending_raw.clear();
}

// 按当前策略交出 pending：开合并时用合并形态，关合并时退回逐行原文。
// 只在“上下文还不知道是否该合并”的地方用（比如流结束时的收尾）。
void flush_pending_by_policy(MapsStream &stream) {
    if (hide_feature_enabled(kHideMapsMerge)) {
        flush_pending(stream);
    } else {
        flush_pending_verbatim(stream);
    }
}

// 丢弃当前 pending（不输出任何东西）。凡是“重置这条流”的地方都要用它，
// 否则 pending_raw 会留着上一次的原文，等到下次 flush 时被重复输出。
void drop_pending(MapsStream &stream) {
    stream.has_pending = false;
    stream.pending_raw.clear();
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
    // 解析 / 合并逻辑。
    std::string line = raw_line;
    MapsLineFilter filter = g_line_filter.load(std::memory_order_acquire);
    const bool consumed = filter != nullptr && filter(line);
    if (consumed && line.empty()) {
        // 被丢弃的行同样要结束当前 pending：否则 pending 会一直留到后面某一行才被
        // flush，输出顺序就和输入顺序不一致（隐藏的区间后面的那一行会先于 pending
        // 输出）。地址连续性检查能挡住跨空洞的合并，但输出顺序不能靠它。
        //
        // 合并已经关掉时 pending 里可能还压着合并形态的数据（策略刚被改过），这时
        // 必须退回逐行原文，见 flush_pending_verbatim 的说明。
        flush_pending_by_policy(stream);
        return;
    }

    // 合并是策略项，默认关闭（见 hide_policy.h）：它直接改写调用方看到的分区拓扑
    // （区间数量与边界），而这正是扫描器用来枚举内存的东西 —— 合并出的区间在
    // /proc/pid/mem 上并不真的连续，按区间首尾去读会撞上空洞。关闭时连解析都省掉，
    // 直接把（可能被过滤器改写过的）行原样输出，转换路径上唯一的动作就是行过滤本身。
    if (!hide_feature_enabled(kHideMapsMerge)) {
        flush_pending_verbatim(stream);
        stream.out += line;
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
        stream.pending_raw += line;
        return;
    }

    // 上一个合并条目已经结束，输出它，再开始累积新的。
    flush_pending(stream);
    stream.pending = std::move(entry);
    stream.pending_raw = std::move(line);
    stream.has_pending = true;
}

void mark_broken(MapsStream &stream) {
    if (!stream.broken) {
        stream.broken = true;
        LOGW("map hider: maps conversion failed; this fd now passes through verbatim");
    }
}

// 单行转换的“原子”封装（fail-open）。
//
// 转换过程中唯一现实的异常来源是 std::string 的分配（maps 动辄上百 KB）。如果
// 让异常穿过 libc `read`，调用方（ART、bionic、Unity、各种扫描器）会直接崩在
// 一个不该抛异常的 C 函数里；如果捕获后输出“写了一半”的行，调用方解析出的区间
// 会错位。因此这里回滚到进入前的输出长度，把**原始行**原样交出，并把这条流标记
// 为 broken：之后所有字节都不再改写，直接透传。
//
// 极端情况下（回滚前刚好 flush 过 pending）会丢一行合并条目 —— 但那已经是分配
// 失败场景，进程整体都处在不可用状态，保住“输出一定是合法 maps 文本”优先。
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
        // 恢复动作本身也要防异常：收缩 out 不会分配，但再追加一行可能会失败。
        // 任何一步再失败都不能让异常继续往外传（外面的调用方是 C 语义的 read）。
        mark_broken(stream);
        try {
            stream.out.resize(mark);
        } catch (...) {
            // resize 只收缩，正常情况下不会抛；真抛了也只能维持现状。
        }
        drop_pending(stream);
        try {
            stream.out += raw_line;
        } catch (...) {
            // 连一行都放不下：broken 已置位，后续字节仍会尝试透传。
        }
    }
}

// final=false：只处理完整行，行尾半行留在 raw 里等下次 read。
// final=true ：把残留内容当成最后一行处理，并输出所有 pending。
void process_lines(MapsStream &stream, bool final) {
    if (stream.broken) {
        // 已降级：读到的字节原样交出，不再做任何改写 / 合并。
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
        // substr 本身分配失败：先丢掉已经处理过的前缀（它们已经在 out 里了），
        // 剩下的原始字节在降级模式下原样输出。
        if (begin > 0) {
            stream.raw.erase(0, begin);
        }
        mark_broken(stream);
        return;
    }
    if (begin > 0) {
        stream.raw.erase(0, begin);
    }

    if (final) {
        if (!stream.raw.empty()) {
            handle_line_guarded(stream, stream.raw);
            stream.raw.clear();
        }
        try {
            flush_pending_by_policy(stream);
        } catch (...) {
            // 最后一个合并条目写不出去：宁可丢弃它，也不能让异常穿过 read。
            mark_broken(stream);
            drop_pending(stream);
        }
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

// 该路径是否指向“本进程”。maps 的路径有这几种合法形态：
//   /proc/self/maps            /proc/thread-self/maps
//   /proc/<pid>/maps           /proc/<pid>/task/<tid>/maps
//   /proc/self/task/<tid>/maps
//
// 只认“前缀是 /proc/ + 紧接着是本进程的标识”这一种形态；pid 后面必须紧跟 '/'
// 或结束，否则 /proc/1234 会被当成 /proc/123 的匹配。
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
    if (kind == MapsKind::kNone) {
        return MapsKind::kNone;
    }
    // 默认不碰别的进程的 maps：本进程里跑着的其它工具（内存扫描器、调试器、
    // 反作弊探针）读别人的 maps 时，看到的应该是真实拓扑。改写别人的视图既
    // 帮不上自己的隐蔽性，又会让“扫描器解析另一进程内存布局”直接失败。
    if (!hide_feature_enabled(kHideMapsCrossProcess) && !path_is_self(target)) {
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
        drop_pending(*stream);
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

// 策略在运行期被关掉之后，这条流里可能还压着**已经从内核读走、但还没交给调用方**
// 的字节：`out`（转换完成）与 `raw`（读到但没凑成整行）。此时直接退化成透传会让
// 调用方从当前内核偏移继续读，这些字节就永久缺失 —— 又变成“maps 少一段”。
// 所以先把它们退回原文形态（不再过滤、不再合并），之后的读才交给内核。
void collapse_output(MapsStream &stream) {
    try {
        flush_pending_verbatim(stream);
        if (!stream.raw.empty()) {
            // out 里是更早的完整行，raw 是它们之后的尾巴，顺序天然正确。
            stream.out += stream.raw;
            stream.raw.clear();
        }
    } catch (...) {
        // 放不下就只能丢这一段：已经进入降级路径，保住“不把异常带进 read”优先。
        mark_broken(stream);
        drop_pending(stream);
        stream.raw.clear();
    }
}

// map hider 被关掉后的读取：先把该 fd 里遗留的字节交完，之后直接透传。
ssize_t drain_or_passthrough(int fd, void *buf, size_t count) {
    if (!tracked_fd(fd)) {
        return passthrough_read(fd, buf, count);
    }
    MapsStream *stream = g_streams[fd].load(std::memory_order_acquire);
    if (stream == nullptr || stream == kIgnored) {
        return passthrough_read(fd, buf, count);
    }

    // fd 可能已经被 dup2 / close_range / 裸 syscall 换成了别的文件，而那条路径不
    // 经过 close hook，槽位没清。此时把残留的 maps 文本交出去会把上层数据搞坏
    // （典型是 Unity: Inflate Error: invalid code lengths set），所以先确认它还是
    // 同一种 maps 文件。分类要发 readlinkat，必须在锁外。
    const MapsKind current = classify_fd(fd);

    size_t length = 0;
    bool finished = false;
    bool stale = false;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        if (g_streams[fd].load(std::memory_order_relaxed) != stream) {
            // 槽位已经换人：既不能解引用 stream，也不能在锁内发 read。
            stale = true;
        } else {
            const MapsKind expected = stream->smaps ? MapsKind::kSmaps : MapsKind::kMaps;
            if (current == expected) {
                collapse_output(*stream);
                if (!stream->out.empty()) {
                    length = std::min(count, stream->out.size());
                    memcpy(buf, stream->out.data(), length);
                    try {
                        stream->out.erase(0, length);
                    } catch (...) {
                        stream->out.clear();
                    }
                }
                finished = stream->out.empty();
            } else {
                // fd 已经不是当初那个 maps 文件了：残留的转换状态一文不值，更不
                // 能交出去。丢掉状态，让调用方直接读真文件。
                finished = true;
            }
        }
    }
    if (stale) {
        return passthrough_read(fd, buf, count);
    }
    if (finished) {
        // 只清自己那一格（期间可能有别的线程给同一个 fd 发布了新状态，绝不能用
        // release_stream 去清“当前槽位里的任意对象”）。
        //
        // 只清槽不 delete：别的线程可能已经取到这个裸指针、正在锁外读 stream->smaps
        // （hooked_read 里 classify_fd 之后就是这种形态），立即释放会把那个读者变成
        // use-after-free。关闭改写是极低频事件，遗弃几十字节的对象可以接受 —— 这和
        // hooked_read 里“fd 被 dup2/close_range 换掉”那条路径的做法一致。
        MapsStream *expected = stream;
        g_streams[fd].compare_exchange_strong(expected, nullptr,
                                              std::memory_order_release,
                                              std::memory_order_acquire);
    }
    if (length > 0) {
        return static_cast<ssize_t>(length);
    }
    return passthrough_read(fd, buf, count);
}

ssize_t hooked_read(int fd, void *buf, size_t count) {
    ReadFn real = g_read.get();
    if (real == nullptr) {
        return static_cast<ssize_t>(syscall(__NR_read, fd, buf, count));
    }

    if (buf == nullptr || count == 0) {
        return passthrough_read(fd, buf, count);
    }

    // 被关掉时不能一把丢给内核：这条 fd 上可能有还没交出去的字节。
    if (!g_enabled.load(std::memory_order_relaxed)) {
        return drain_or_passthrough(fd, buf, count);
    }

    // 快路径：既没有行过滤器、也没开合并时，maps 的转换结果和原文完全相同。
    // 这种情况下连 fd 分类都不用做，直接把 read 交给内核 —— 进程里所有读 /proc/self/maps
    // 的调用（ART、anr、各种扫描器）都少一层转发。
    //
    // 唯一的例外是这个 fd 上已经有转换状态（策略在运行期被改过，比如关掉合并）：
    // 那种情况 out 里可能还压着没交出去的字节，跳过流处理会直接丢数据，只能继续
    // 走完整路径（此时 handle_line 不合并也不过滤，输出与原文一致）。
    if (g_line_filter.load(std::memory_order_acquire) == nullptr &&
        !hide_feature_enabled(kHideMapsMerge) &&
        (g_streams == nullptr || fd < 0 || fd >= g_fd_capacity ||
         g_streams[fd].load(std::memory_order_acquire) == nullptr)) {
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
                        drop_pending(*stream);
                        stream->suppress_details = false;
                        stream->kernel_position = position;
                        stream->position_valid = true;
                    }
                }

                if (!stream->out.empty()) {
                    const size_t length = std::min(count, stream->out.size());
                    memcpy(buf, stream->out.data(), length);
                    // erase 可能失败（分配），但它只是腾空间；失败也不影响已经拷出去的
                    // 字节。绝不能让异常穿过 read。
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
            // 读内核期间该 fd 已被 close(s) / 复用：不能再解引用 stream，但 chunk 里
            // 这段字节是从内核读到的有效数据，必须原样交给调用方。
            //
            // 绝不能在这里返回 0：对 read(2) 来说 0 就是 EOF，调用方会把“只读了一半
            // 的 /proc/self/maps”当成完整文件 —— 内存扫描器（GameGuardian 等）正是
            // 靠它枚举分区，缺一段就等于那段内存“不存在”，表现就是扫不到 A 内存。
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
            // process_lines 内部已经逐段 try/catch，这里再兜一层：它是最后一道
            // 关卡，异常一旦跨出去就直接落在调用方的 read 里。
            try {
                process_lines(*stream, true);
            } catch (...) {
                mark_broken(*stream);
                drop_pending(*stream);
            }
            stream->eof = true;
            continue;
        }

        stream->kernel_position += static_cast<size_t>(read_bytes);
        try {
            stream->raw.append(chunk, static_cast<size_t>(read_bytes));
            process_lines(*stream, false);
        } catch (...) {
            // 分配失败（std::bad_alloc）。绝不能让异常穿过 libc 的 read：调用方是
            // ART / bionic / 第三方扫描器，它们按 C 语义调用 read，栈上没有为异常
            // 展开做的准备。这里降级为“原样透传”，并让这条 fd 之后都不再改写。
            //
            // 顺序很重要：raw 是更早读到的字节，chunk 是这次读到的，二者拼起来才是
            // 完整的原始字节流。append 失败时 raw 保持原样（std::string 的强保证），
            // 所以两个都要输出。
            mark_broken(*stream);
            drop_pending(*stream);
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

// ---------------------------------------------------------------------------
// 自检：hook 之后的 maps 视图里，不允许出现原始视图里没有的区间
// ---------------------------------------------------------------------------

// 取出一行 maps 的 "start-end" 文本。解析失败返回 false。
bool line_range_token(const std::string &line, std::string &token) {
    const size_t dash = line.find('-');
    if (dash == std::string::npos || dash == 0) {
        return false;
    }
    // 内核输出的是小写，但这里放宽到大小写都认：自检只要一次误判就会把功能关掉，
    // 不值得为了“严格”冒这个险（认错只会让 token 多几位，仍然能做相等比较）。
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
    // 自检读取自身要有上限：/proc/self/maps 正常在几百 KB 以内，8 MiB 足够，
    // 超过说明转换路径出了问题，宁可判失败也不要无限读。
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
//
// 被过滤器隐藏的区间可以“缺席”（那是有意为之），但**不允许凭空多出**一段：
// 扫描器拿到假区间后按 [start,end) 去读 /proc/pid/mem，会读到自己从没见过的
// 地址（或者撞上空洞），表现就是“某类内存扫不到 / 扫出来的东西对不上”。
//
// 合并关闭时，转换路径上只有“删行”和“（过滤器）改写行”两种动作，正常情况下
// 不可能造出新区间。这条检查主要盯两处仍然可能出错的地方：
//   1. 合并曾经开着、随后被策略关掉：那条 fd 的 pending 里还留着已经推过 end 的
//      合并条目。这条路已经用 flush_pending_verbatim / flush_pending_by_policy
//      堵上了（退回逐行原文），检查在这里只是兜底；
//   2. 行过滤器改写了 start/end 字段（link 目前只删行，但接口允许改写）。
// 换句话说，它是个安全网：一旦哪天转换逻辑真的开始造区间，这里会立刻发现并降级。
//
// maps 是活的视图：两次读取之间进程随时可能 mmap/munmap（加载一个 so 就会多出几段）。
// 因此取三份快照 —— 原始、hook 后、再原始 —— 只在“两份原始快照里都没有”时才判定
// 为凭空多出。这样既不会把新加载的模块误判成伪造区间，也不会漏掉真正的错误合并
// （滞留的合并条目在两个时刻都不存在）。
bool verify_map_view_impl() {
    if (!g_installed.load(std::memory_order_acquire) || g_read.get() == nullptr) {
        return true;
    }
    // 已经关掉改写：之后所有读都走 drain_or_passthrough / passthrough，hook 视图
    // 与原始视图必然一致，再做一次快照只是白读两份 maps。
    if (!g_enabled.load(std::memory_order_acquire)) {
        LOGI("map hider: self-check skipped (rewriting is disabled)");
        return true;
    }
    // 开启合并时，拓扑本来就会被改写，这条不变量不成立；跳过而不是误报。
    if (hide_feature_enabled(kHideMapsMerge)) {
        LOGW("map hider: self-check skipped (maps-merge rewrites topology by design)");
        return true;
    }

    std::string raw_before;
    std::string hook_view;
    std::string raw_after;
    if (!read_maps_snapshot(false, raw_before)) {
        // 打不开 / 读失败不算失败：避免因为 fd 耗尽之类的环境限制把功能关掉。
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
    std::sort(raw_tokens.begin(), raw_tokens.end());
    raw_tokens.erase(std::unique(raw_tokens.begin(), raw_tokens.end()),
                     raw_tokens.end());

    std::vector<std::string> hook_tokens;
    collect_range_tokens(hook_view, hook_tokens);

    size_t checked = 0;
    size_t fabricated = 0;
    std::string sample;
    for (const std::string &token : hook_tokens) {
        ++checked;
        if (!std::binary_search(raw_tokens.begin(), raw_tokens.end(), token)) {
            ++fabricated;
            if (sample.empty()) {
                sample = token;
            }
        }
    }

    if (fabricated != 0) {
        LOGE("map hider: self-check found %zu fabricated range(s) out of %zu "
             "(first=%s); memory view is inconsistent, disabling",
             fabricated, checked, sample.c_str());
        return false;
    }
    LOGI("map hider: self-check ok (%zu ranges, %zu raw)", checked, raw_tokens.size());
    return true;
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

    // read 是核心：没有它就既不能过滤也不能合并，整个功能失效。
    if (!installer.hook("read", hooked_read, g_read)) {
        LOGE("map hider: unable to hook read; maps stays unfiltered");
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

bool verify_map_view() {
    // 自检会拼出整份 maps 文本（几百 KB 的 std::string / vector），分配失败是现实
    // 可能。异常绝不能跨出去（调用方是 JNI 与 link 的 C 接口），而 OOM 本身也不
    // 该被当成“视图不一致”—— 返回 true 表示“没查到问题”，不据此关闭功能。
    try {
        return verify_map_view_impl();
    } catch (...) {
        LOGW("map hider: self-check aborted (allocation failure); skipped");
        return true;
    }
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
