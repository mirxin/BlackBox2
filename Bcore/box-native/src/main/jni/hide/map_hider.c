#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hide/hide.h"

#include <fcntl.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#include "common/syscall_util.h"
#include "hook/hook.h"
#include "log.h"

// 只跟踪 [0, kMaxTrackedFd) 范围内的 fd。maps 的 fd 不会很大；超出范围的直接透传，
// 避免为每个进程都维护一张巨大的表。
#define BOX_HIDE_MAX_TRACKED_FD (1 << 15)

// 每次向内核读取的字节数。跨 read 的半行会被缓冲，因此这里多读一点是正常的。
#define BOX_HIDE_READ_CHUNK 4096

// 自检读取自身要有上限：/proc/self/maps 正常在几百 KB 以内，8 MiB 足够。
#define BOX_HIDE_VERIFY_MAX_BYTES (8u << 20)

typedef ssize_t (*box_hide_read_fn_t)(int, void *, size_t);
typedef int (*box_hide_close_fn_t)(int);
typedef off_t (*box_hide_lseek_fn_t)(int, off_t, int);

// 一个被识别为 maps / smaps 的 fd 对应一个转换流。
//
// C: 旧实现用两个 std::string（raw / out）承载字节流，这里换成 box_buf_t：语义同样是
//    「可增长字节缓冲 + 从头部消费」，但不再有异常。
typedef struct box_hide_maps_stream {
    box_buf_t raw;   // 已从内核读到、还没凑成完整行的字节
    box_buf_t out;   // 已转换好、等待返回给调用方的字节

    // C: 逐行转换用的行缓冲，同一个流上反复复用（reset 后重填），避免每行一次 malloc。
    //    旧实现的 std::string line 是每行一次构造。
    box_buf_t line;

    bool eof;
    // 我们已经从这个 fd 向内核读了多少字节（即内核 fd 偏移应有的值），用来识别
    // fd 号被复用：新 open 的 fd 偏移是 0，靠这个差值就能发现并丢弃旧状态。
    size_t kernel_position;
    bool position_valid;

    // smaps：每个 VMA 头后面跟多行明细，只做行级过滤。
    bool smaps;
    // 当前 smaps 记录已被过滤器整体隐藏，明细行也要一并丢弃。
    bool suppress_details;

    // 转换过程中出过无法恢复的错误（分配失败等）。置位后本流不再做任何改写。
    bool broken;
} box_hide_maps_stream_t;

// “这个 fd 不是 maps”的缓存标记。用一个静态变量的地址做哨兵，绝不解引用。
static int g_ignored_marker;
static box_hide_maps_stream_t *const g_ignored =
        (box_hide_maps_stream_t *)(void *)&g_ignored_marker;

// 保护 fd 表与所有 MapsStream 的内容。只有第一次遇到某个 fd，以及真正读取 maps
// 时才需要拿这把锁；普通 fd 走了缓存，热路径上没有锁。
static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;

// 安装互斥：与 g_mutex 分开，避免安装 hook 时触发的 read（Dobby 内部）递归进入
// g_mutex 造成死锁。
static pthread_mutex_t g_install_mutex = PTHREAD_MUTEX_INITIALIZER;

// 安装时一次性分配，之后不再改动；进程退出时装好的 hook 也不再拆，所以不需要释放。
static _Atomic(box_hide_maps_stream_t *) *g_streams = NULL;
static int g_fd_capacity = 0;

static _Atomic bool g_installed = false;
// 只有 close hook 装上以后，才能安全地缓存“某 fd 不是 maps”的结论：fd 关闭后会
// 被复用，若缓存不失效，复用到 maps 的 fd 会被漏掉。
static _Atomic bool g_cache_negative = false;

static box_hook_slot_t g_read = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_close = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_lseek = BOX_HOOK_SLOT_INIT;

// maps / smaps 行过滤器与 read / close 观察者，均由其它模块注册，热路径上只读。
static _Atomic(box_hide_maps_line_filter_t) g_line_filter = NULL;
static _Atomic(box_hide_read_sink_t) g_read_sink = NULL;
static _Atomic(box_hide_fd_close_sink_t) g_fd_close_sink = NULL;

static box_hide_read_fn_t real_read(void) {
    return (box_hide_read_fn_t)box_hook_slot_get(&g_read);
}

static box_hide_close_fn_t real_close(void) {
    return (box_hide_close_fn_t)box_hook_slot_get(&g_close);
}

static box_hide_lseek_fn_t real_lseek(void) {
    return (box_hide_lseek_fn_t)box_hook_slot_get(&g_lseek);
}

// ---------------------------------------------------------------------------
// 缓冲辅助
// ---------------------------------------------------------------------------

// box_buf_append 失败后 failed 会一直粘住，后续 append 永远失败。旧实现里 std::string
// 的 append 抛异常之后对象本身仍然可用，因此这里失败时把 failed 清掉：调用方按「这一次
// 没放进去」处理，与旧实现的 fail-open 路径一致。
static bool buf_append(box_buf_t *buf, const void *data, size_t size) {
    if (box_buf_append(buf, data, size)) {
        return true;
    }
    buf->failed = false;
    return false;
}

// 丢弃前 count 个字节。旧实现的 std::string::erase 只会收缩、不会抛异常，这里用 memmove。
static void buf_erase_front(box_buf_t *buf, size_t count) {
    if (buf == NULL || count == 0 || buf->size == 0) {
        return;
    }
    if (count >= buf->size) {
        buf->size = 0;
        return;
    }
    memmove(buf->data, buf->data + count, buf->size - count);
    buf->size -= count;
}

// ---------------------------------------------------------------------------
// 行解析
// ---------------------------------------------------------------------------

static inline bool is_hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

// smaps 的明细行（Size:/Rss:/VmFlags: ...）不以地址开头，只有 VMA 头行是
// “十六进制地址-十六进制地址”。据此区分，用于把被隐藏记录后面的明细一起吞掉。
static bool is_vma_header(const uint8_t *line, size_t size) {
    size_t pos = 0;
    while (pos < size && is_hex_digit((char)line[pos])) {
        ++pos;
    }
    return pos > 0 && pos < size && line[pos] == '-';
}

// C: 旧实现的过滤器签名是 bool(std::string&)，直接就地改写行内容；C 版本按契约改成
//    bool(box_buf_t*)，同样可改写、可清空。调用前用 box_buf_cstr() 补上结尾 '\0'，
//    保持「过滤器拿到的一定是合法的 C 字符串」这一点与旧实现一致（std::string 始终
//    以 '\0' 结尾，旧 link 过滤器就是靠 c_str() 取路径的）。
static bool apply_line_filter(box_buf_t *line) {
    box_hide_maps_line_filter_t filter =
            atomic_load_explicit(&g_line_filter, memory_order_acquire);
    if (filter == NULL) {
        return false;
    }
    // 过滤器可能把 line 当 C 字符串读，所以先补结尾 '\0'（std::string 天然带）。
    (void)box_buf_cstr(line);
    if (line->failed) {
        // 连 1 字节的结尾都放不下：按「不过滤」处理，把控制权还给原样输出分支。
        line->failed = false;
        return false;
    }
    return filter(line);
}

// 返回 false 表示分配失败：调用方按旧实现的 catch 分支处理（标 broken + 原样透传）。
static bool handle_smaps_line(box_hide_maps_stream_t *stream, const uint8_t *line,
                              size_t size) {
    if (!is_vma_header(line, size)) {
        if (!stream->suppress_details) {
            return buf_append(&stream->out, line, size);
        }
        return true;
    }

    box_buf_reset(&stream->line);
    if (!buf_append(&stream->line, line, size)) {
        return false;
    }
    if (apply_line_filter(&stream->line)) {
        if (stream->line.size == 0) {
            stream->suppress_details = true;
            return true;
        }
        stream->suppress_details = false;
        return buf_append(&stream->out, stream->line.data, stream->line.size);
    }

    stream->suppress_details = false;
    return buf_append(&stream->out, line, size);
}

static bool handle_line(box_hide_maps_stream_t *stream, const uint8_t *raw_line,
                        size_t size) {
    if (stream->smaps) {
        return handle_smaps_line(stream, raw_line, size);
    }
    // 行过滤器可以隐藏（清空）或改写某一行，其余内容原样输出。
    box_buf_reset(&stream->line);
    if (!buf_append(&stream->line, raw_line, size)) {
        return false;
    }
    const bool filtered = apply_line_filter(&stream->line);
    if (filtered && stream->line.size == 0) {
        return true;
    }
    return buf_append(&stream->out, stream->line.data, stream->line.size);
}

static void mark_broken(box_hide_maps_stream_t *stream) {
    if (!stream->broken) {
        stream->broken = true;
        LOGW("map hider: maps conversion failed; this fd now passes through verbatim");
    }
}

// 单行转换的 fail-open 封装：分配失败时回滚到进入前的输出长度，把原始行原样交出，
// 并把这条流标记为 broken。
//
// C: 旧实现用 try/catch 兜住 std::bad_alloc（异常绝不能穿过 libc 的 read 到达调用方）；
//    C 里 append 返回 false 就是同一个信号，因此这里把它转成 broken + 原样透传。
static void handle_line_guarded(box_hide_maps_stream_t *stream, const uint8_t *raw_line,
                               size_t size) {
    if (stream->broken) {
        // 已降级且仍然放不下：丢掉这一行，但绝不把半截状态带进 read。
        (void)buf_append(&stream->out, raw_line, size);
        return;
    }
    const size_t mark = stream->out.size;
    if (handle_line(stream, raw_line, size)) {
        return;
    }
    mark_broken(stream);
    // 只收缩不搬迁：data 仍然有效，回滚到进入前的长度即可。
    stream->out.size = mark;
    stream->out.failed = false;
    (void)buf_append(&stream->out, raw_line, size);
}

// final=false：只处理完整行，行尾半行留在 raw 里等下次 read。
// final=true ：把残留内容当成最后一行处理。
static void process_lines(box_hide_maps_stream_t *stream, bool final) {
    if (stream->broken) {
        // 已降级：读到的字节原样交出，不再做任何改写。
        if (stream->raw.size != 0) {
            (void)buf_append(&stream->out, stream->raw.data, stream->raw.size);
            // C: 旧实现是 std::string::clear()，对象清空后仍可继续使用；box_buf_reset 同时
            //    清掉 sticky 的 failed 标志，保持同样的「清空即可复用」语义。
            box_buf_reset(&stream->raw);
        }
        return;
    }

    size_t begin = 0;
    for (;;) {
        if (stream->raw.data == NULL || begin >= stream->raw.size) {
            break;
        }
        // 手写 memchr：raw 里可能有任意二进制，只用长度界定。
        const uint8_t *found = (const uint8_t *)memchr(stream->raw.data + begin, '\n',
                                                      stream->raw.size - begin);
        if (found == NULL) {
            break;
        }
        const size_t newline = (size_t)(found - stream->raw.data);
        handle_line_guarded(stream, stream->raw.data + begin, newline - begin + 1);
        begin = newline + 1;
    }
    if (begin > 0) {
        buf_erase_front(&stream->raw, begin);
    }

    if (final && stream->raw.size != 0) {
        handle_line_guarded(stream, stream->raw.data, stream->raw.size);
        box_buf_reset(&stream->raw);
    }
}

// ---------------------------------------------------------------------------
// fd 识别
// ---------------------------------------------------------------------------

// maps 与 smaps 是同一族 /proc VMA 视图，处理方式不同：
//   - maps：每行一个 VMA，只做行过滤；
//   - smaps：每个 VMA 后跟缩进明细，头行被隐藏时明细也要一起吞掉。
typedef enum box_hide_maps_kind {
    BOX_HIDE_MAPS_KIND_NONE,
    BOX_HIDE_MAPS_KIND_MAPS,
    BOX_HIDE_MAPS_KIND_SMAPS,
} box_hide_maps_kind_t;

static box_hide_maps_kind_t maps_kind_of_path(const char *path) {
    static const char g_proc_prefix[] = "/proc/";
    if (path == NULL || strncmp(path, g_proc_prefix, sizeof(g_proc_prefix) - 1) != 0) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    const char *base = strrchr(path, '/');
    if (base == NULL) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    ++base;
    if (strcmp(base, "maps") == 0) {
        return BOX_HIDE_MAPS_KIND_MAPS;
    }
    if (strcmp(base, "smaps") == 0) {
        return BOX_HIDE_MAPS_KIND_SMAPS;
    }
    return BOX_HIDE_MAPS_KIND_NONE;
}

// 该路径是否指向“本进程”。maps 的路径有这几种合法形态：
//   /proc/self/maps            /proc/thread-self/maps
//   /proc/<pid>/maps           /proc/<pid>/task/<tid>/maps
//   /proc/self/task/<tid>/maps
static bool path_is_self(const char *path) {
    static const char g_proc_prefix[] = "/proc/";
    if (path == NULL || strncmp(path, g_proc_prefix, sizeof(g_proc_prefix) - 1) != 0) {
        return false;
    }
    const char *begin = path + sizeof(g_proc_prefix) - 1;

    char pid_text[16];
    const int written = snprintf(pid_text, sizeof(pid_text), "%d", (int)getpid());
    if (written <= 0) {
        return false;
    }
    const size_t pid_length = (size_t)written;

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
static box_hide_maps_kind_t classify_fd(int fd) {
    char link_path[64];
    snprintf(link_path, sizeof(link_path), "/proc/self/fd/%d", fd);

    char target[PATH_MAX];
    // 用原始 syscall，绕开 io 模块可能安装的 readlink 路径重定向。
    const ssize_t length = sys_readlinkat(AT_FDCWD, link_path, target, sizeof(target) - 1);
    if (length <= 0) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    target[length] = '\0';
    const box_hide_maps_kind_t kind = maps_kind_of_path(target);
    if (kind == BOX_HIDE_MAPS_KIND_NONE || !path_is_self(target)) {
        return BOX_HIDE_MAPS_KIND_NONE;
    }
    return kind;
}

// ---------------------------------------------------------------------------
// 流管理
// ---------------------------------------------------------------------------

static bool tracked_fd(int fd) {
    return g_streams != NULL && fd >= 0 && fd < g_fd_capacity;
}

static void free_stream(box_hide_maps_stream_t *stream) {
    if (stream == NULL) {
        return;
    }
    box_buf_free(&stream->raw);
    box_buf_free(&stream->out);
    box_buf_free(&stream->line);
    free(stream);
}

static void release_stream(int fd) {
    if (!tracked_fd(fd)) {
        return;
    }
    if (atomic_load_explicit(&g_streams[fd], memory_order_acquire) == NULL) {
        return;  // 热路径：绝大多数 fd 从未被 read 过或已被清理
    }

    box_hide_maps_stream_t *doomed = NULL;
    pthread_mutex_lock(&g_mutex);
    box_hide_maps_stream_t *stream = atomic_load_explicit(&g_streams[fd], memory_order_relaxed);
    if (stream != NULL) {
        atomic_store_explicit(&g_streams[fd], NULL, memory_order_release);
        if (stream != g_ignored) {
            doomed = stream;
        }
    }
    pthread_mutex_unlock(&g_mutex);

    // 释放放到锁外：MapsStream 里的缓冲区可能很大，释放时 Scudo 可能 madvise/munmap，
    // 那会去抢 mmap_lock；持着 g_mutex 抢 mmap_lock 就是锁序反转。
    free_stream(doomed);
}

static void reset_stream(int fd) {
    if (!tracked_fd(fd)) {
        return;
    }
    box_hide_maps_stream_t *stream =
            atomic_load_explicit(&g_streams[fd], memory_order_acquire);
    if (stream == NULL || stream == g_ignored) {
        return;
    }

    pthread_mutex_lock(&g_mutex);
    stream = atomic_load_explicit(&g_streams[fd], memory_order_relaxed);
    if (stream != NULL && stream != g_ignored) {
        box_buf_reset(&stream->raw);
        box_buf_reset(&stream->out);
        stream->eof = false;
        stream->suppress_details = false;
    }
    pthread_mutex_unlock(&g_mutex);
}

static box_hide_maps_stream_t *lookup_stream(int fd) {
    if (!atomic_load_explicit(&g_installed, memory_order_acquire) || !tracked_fd(fd)) {
        return NULL;
    }

    box_hide_maps_stream_t *stream =
            atomic_load_explicit(&g_streams[fd], memory_order_acquire);
    if (stream == g_ignored) {
        return NULL;
    }
    if (stream != NULL) {
        return stream;
    }

    // 分类过程刻意不取任何锁：ART 的 CMC GC 会在持 mmap_write_lock 的情况下处理
    // userfaultfd 缺页，而缺页处理会 read(uffd_fd) 走到这里。若这里要等一把正被
    // “读 /proc/self/maps（需要 mmap_read_lock）”的线程持有的全局锁，就是锁序反转。
    // classify_fd 用的是裸 readlinkat，本身不需要 mmap_lock。
    const box_hide_maps_kind_t kind = classify_fd(fd);
    if (kind == BOX_HIDE_MAPS_KIND_NONE) {
        if (atomic_load_explicit(&g_cache_negative, memory_order_acquire)) {
            box_hide_maps_stream_t *expected = NULL;
            atomic_compare_exchange_strong_explicit(&g_streams[fd], &expected, g_ignored,
                                                    memory_order_release,
                                                    memory_order_acquire);
        }
        return NULL;
    }

    // C: 旧实现用 new (std::nothrow)，这里用 calloc；零初始化即是流的所有初始状态。
    box_hide_maps_stream_t *fresh =
            (box_hide_maps_stream_t *)calloc(1, sizeof(*fresh));
    if (fresh == NULL) {
        return NULL;
    }
    fresh->smaps = (kind == BOX_HIDE_MAPS_KIND_SMAPS);
    box_hide_maps_stream_t *expected = NULL;
    if (!atomic_compare_exchange_strong_explicit(&g_streams[fd], &expected, fresh,
                                                 memory_order_release,
                                                 memory_order_acquire)) {
        // 别的线程同时发布了状态：以它为准。
        free_stream(fresh);
        stream = expected;
    } else {
        stream = fresh;
    }
    return stream == g_ignored ? NULL : stream;
}

// ---------------------------------------------------------------------------
// Hook 本体
// ---------------------------------------------------------------------------

// 非 maps fd 的透传：先读内核，再交给观察者。maps / smaps 的转换路径内部调用
// 原 read 时不经过它。
static ssize_t passthrough_read(int fd, void *buf, size_t count) {
    box_hide_read_fn_t real = real_read();
    const ssize_t n = real != NULL ? real(fd, buf, count)
                                   : (ssize_t)syscall(__NR_read, fd, buf, count);
    if (n > 0) {
        const box_hide_read_sink_t sink =
                atomic_load_explicit(&g_read_sink, memory_order_acquire);
        if (sink != NULL) {
            sink(fd, buf, (size_t)n);
        }
    }
    return n;
}

static ssize_t hooked_read(int fd, void *buf, size_t count) {
    box_hide_read_fn_t real = real_read();
    if (real == NULL) {
        return (ssize_t)syscall(__NR_read, fd, buf, count);
    }

    if (buf == NULL || count == 0) {
        return passthrough_read(fd, buf, count);
    }

    // 快路径：既没有行过滤器、没有 read 观察者，这个 fd 上也没有转换状态时，
    // 转换结果与原文完全相同，直接把 read 交给内核。
    if (atomic_load_explicit(&g_line_filter, memory_order_acquire) == NULL &&
        atomic_load_explicit(&g_read_sink, memory_order_acquire) == NULL &&
        (g_streams == NULL || fd < 0 || fd >= g_fd_capacity ||
         atomic_load_explicit(&g_streams[fd], memory_order_acquire) == NULL)) {
        return passthrough_read(fd, buf, count);
    }

    box_hide_maps_stream_t *stream = lookup_stream(fd);
    if (stream == NULL) {
        return passthrough_read(fd, buf, count);
    }

    // lookup_stream() 返回的是裸指针，取到它之后、进入 g_mutex 之前，别的线程可能已经
    // close(fd) 并经由 release_stream() 把它释放掉。因此所有对 stream 的解引用都
    // 必须在锁内、并先重新确认槽位仍然是它。
    //
    // fd 号会被复用，而 dup2/dup3、close_range、裸 syscall(SYS_close) 关闭 fd 时不会
    // 经过 close hook，release_stream() 就不会清表。此时 g_streams[fd] 里还留着上一次
    // maps 的流，fd 被复用成普通文件后，这里会把残留的 maps 文本当成文件内容
    // 返回，直接把上层数据搞坏。所以每次命中缓存的 maps 流都重新确认一次。
    const box_hide_maps_kind_t current_kind = classify_fd(fd);
    const box_hide_maps_kind_t stream_kind =
            stream->smaps ? BOX_HIDE_MAPS_KIND_SMAPS : BOX_HIDE_MAPS_KIND_MAPS;
    if (current_kind != stream_kind) {
        // 无锁清槽：这条路径在 userfaultfd 缺页处理（持 mmap_write_lock）里也会走到，
        // 绝不能在这里取 g_mutex。对象不释放只遗弃。
        box_hide_maps_stream_t *expected = stream;
        atomic_compare_exchange_strong_explicit(&g_streams[fd], &expected, NULL,
                                                memory_order_release,
                                                memory_order_acquire);
        return passthrough_read(fd, buf, count);
    }

    char chunk[BOX_HIDE_READ_CHUNK];
    for (;;) {
        // 纯偏移查询，不涉及 mmap_lock，可以放在锁外。
        const long kernel_offset = syscall(__NR_lseek, fd, 0, SEEK_CUR);

        // ---- 锁内：只判断状态 / 吐缓冲，绝不发任何可能阻塞的系统调用 ----
        bool recycled = false;
        bool produced = false;
        size_t produced_length = 0;
        pthread_mutex_lock(&g_mutex);
        if (atomic_load_explicit(&g_streams[fd], memory_order_relaxed) != stream) {
            recycled = true;
        } else {
            // fd 复用的第二种形式：fd 号又被打开成另一份 maps，残留流却已经 EOF。
            // 新 open 的内核偏移是 0，与残留流的累计位置不一致就丢弃旧状态。
            if (kernel_offset >= 0) {
                const size_t position = (size_t)kernel_offset;
                if (!stream->position_valid || stream->kernel_position != position) {
                    box_buf_reset(&stream->raw);
                    box_buf_reset(&stream->out);
                    stream->eof = false;
                    stream->suppress_details = false;
                    stream->kernel_position = position;
                    stream->position_valid = true;
                }
            }

            if (stream->out.size != 0) {
                produced_length = count < stream->out.size ? count : stream->out.size;
                memcpy(buf, stream->out.data, produced_length);
                // 只腾空间，失败也不影响已经拷出去的字节。
                buf_erase_front(&stream->out, produced_length);
                produced = true;
            } else if (stream->eof) {
                pthread_mutex_unlock(&g_mutex);
                return 0;
            }
        }
        pthread_mutex_unlock(&g_mutex);
        if (recycled) {
            // 流已被 close()/release_stream() 回收：透传，且不能在锁内做这个 read。
            return passthrough_read(fd, buf, count);
        }
        if (produced) {
            return (ssize_t)produced_length;
        }

        // ---- 锁外：向内核要数据 ----
        // 绝不能持着 g_mutex 发这个 read：读 /proc/self/maps 需要 mmap_read_lock，而
        // ART 的 CMC GC 会在持 mmap_write_lock 时处理 userfaultfd 缺页，缺页处理又会
        // read(uffd_fd) 进入本 hook，形成锁序反转。
        const ssize_t read_bytes = real(fd, chunk, sizeof(chunk));
        if (read_bytes < 0) {
            return read_bytes;
        }

        pthread_mutex_lock(&g_mutex);
        if (atomic_load_explicit(&g_streams[fd], memory_order_relaxed) != stream) {
            // 读内核期间该 fd 已被 close / 复用：不能再解引用 stream，但 chunk 里这段
            // 字节是从内核读到的有效数据，必须原样交给调用方。
            //
            // 绝不能在这里返回 0：对 read(2) 来说 0 就是 EOF，调用方会把“只读了一半的
            // /proc/self/maps”当成完整文件。
            if (read_bytes > 0) {
                const size_t length = (size_t)read_bytes < count ? (size_t)read_bytes : count;
                memcpy(buf, chunk, length);
                pthread_mutex_unlock(&g_mutex);
                return (ssize_t)length;
            }
            pthread_mutex_unlock(&g_mutex);
            return read_bytes;
        }
        if (read_bytes == 0) {
            process_lines(stream, true);
            stream->eof = true;
            pthread_mutex_unlock(&g_mutex);
            continue;
        }

        stream->kernel_position += (size_t)read_bytes;
        if (!buf_append(&stream->raw, chunk, (size_t)read_bytes)) {
            // 分配失败。绝不能让半截状态穿过 libc 的 read：调用方按 C 语义调用它。
            // raw 是更早读到的字节，chunk 是这次读到的，二者拼起来才是完整的原始流。
            mark_broken(stream);
            (void)buf_append(&stream->out, stream->raw.data, stream->raw.size);
            (void)buf_append(&stream->out, chunk, (size_t)read_bytes);
            box_buf_reset(&stream->raw);
        } else {
            process_lines(stream, false);
        }
        pthread_mutex_unlock(&g_mutex);
    }
}

static int hooked_close(int fd) {
    box_hide_close_fn_t real = real_close();
    const box_hide_fd_close_sink_t sink =
            atomic_load_explicit(&g_fd_close_sink, memory_order_acquire);
    if (sink != NULL) {
        sink(fd);
    }
    // libc 的 close() 固定以 expected_tag=0 走 android_fdsan_close_with_tag，任何挂
    // 在 fd 号上的陈旧属主 tag（dup2 覆盖、别的库裸 syscall 关闭留下）都会让它
    // fdsan_error 并 abort。这里先把表项清成 unowned，再交给原函数关。
    sys_fd_forget_owner(fd);
    if (real == NULL) {
        // 裸 close 不动 fdsan 的属主表，fd 号复用后会让别人的 close() 撞上陈旧 tag。
        return sys_close(fd);
    }
    release_stream(fd);
    return real(fd);
}

static off_t hooked_lseek(int fd, off_t offset, int whence) {
    box_hide_lseek_fn_t real = real_lseek();
    if (real == NULL) {
        return (off_t)syscall(__NR_lseek, fd, offset, whence);
    }
    const off_t result = real(fd, offset, whence);
    if (result != (off_t)-1) {
        reset_stream(fd);
    }
    return result;
}

// ---------------------------------------------------------------------------
// 自检：hook 之后的 maps 视图里，不允许出现原始视图里没有的区间
// ---------------------------------------------------------------------------

// token 表：NUL 分隔的定长小串集合（“start-end”）。旧实现用
// std::vector<std::string>，这里用 box_buf_t 存 NUL 分隔文本，语义等价且只需一次分配。
typedef box_buf_t box_hide_token_list_t;

// 取出一行 maps 的 "start-end" 文本，写进 out（含结尾 '\0'）。解析失败返回 false。
// 内核给出的地址最多 16 位十六进制，token 最长 33 字节，64 字节足够。
static bool line_range_token(const uint8_t *line, size_t size, char *out, size_t capacity) {
    size_t dash = 0;
    while (dash < size && line[dash] != '-') {
        ++dash;
    }
    if (dash >= size || dash == 0) {
        return false;
    }
    // 内核输出的是小写，但这里大小写都认：自检一次误判就会报出假的不一致。
    size_t end = dash + 1;
    while (end < size) {
        const char c = (char)line[end];
        if (!is_hex_digit(c) && !(c >= 'A' && c <= 'F')) {
            break;
        }
        ++end;
    }
    if (end == dash + 1 || end + 1 > capacity) {
        return false;
    }
    memcpy(out, line, end);
    out[end] = '\0';
    return true;
}

// oom 用来区分“分配失败”和“读失败”：旧实现里前者是 std::bad_alloc（由
// verify_map_view 的 catch 兜住并按“跳过”处理），后者是普通的 false 返回。
static bool read_all_from(int fd, bool hooked, box_buf_t *out, bool *oom) {
    char buffer[BOX_HIDE_READ_CHUNK];
    for (;;) {
        const ssize_t n = hooked ? hooked_read(fd, buffer, sizeof(buffer))
                                 : sys_read(fd, buffer, sizeof(buffer));
        if (n < 0) {
            return false;
        }
        if (n == 0) {
            return true;
        }
        if (!buf_append(out, buffer, (size_t)n)) {
            if (oom != NULL) {
                *oom = true;
            }
            return false;
        }
        if (out->size > BOX_HIDE_VERIFY_MAX_BYTES) {
            return false;
        }
    }
}

// 把一段 maps 文本里每一行的 "start-end" 收集起来。
// 返回 false 表示分配失败（旧实现里这会是 std::bad_alloc，被 verify_map_view 的 catch
// 兜住并按“跳过自检”处理）。
static bool collect_range_tokens(const uint8_t *text, size_t size,
                                 box_hide_token_list_t *tokens) {
    size_t begin = 0;
    for (;;) {
        const uint8_t *found =
                text == NULL ? NULL : (const uint8_t *)memchr(text + begin, '\n', size - begin);
        const size_t end = found == NULL ? size : (size_t)(found - text);
        if (end > begin) {
            char token[64];
            if (line_range_token(text + begin, end - begin, token, sizeof(token))) {
                if (!buf_append(tokens, token, strlen(token) + 1)) {
                    return false;
                }
            }
        }
        if (found == NULL) {
            break;
        }
        begin = end + 1;
    }
    return true;
}

// 遍历 NUL 分隔的 token 表。
static size_t token_list_count(const box_hide_token_list_t *tokens) {
    if (tokens->data == NULL) {
        return 0;
    }
    size_t count = 0;
    size_t offset = 0;
    while (offset < tokens->size) {
        ++count;
        offset += strlen((const char *)tokens->data + offset) + 1;
    }
    return count;
}

static bool token_list_contains(const box_hide_token_list_t *tokens, const char *token) {
    if (tokens->data == NULL) {
        return false;
    }
    size_t offset = 0;
    while (offset < tokens->size) {
        const char *item = (const char *)tokens->data + offset;
        if (strcmp(item, token) == 0) {
            return true;
        }
        offset += strlen(item) + 1;
    }
    return false;
}

// 打开一次 /proc/self/maps 并读全。hooked 为 true 时走 hook 之后的 read（也就是
// 真正交给扫描器的那个视图）。
//
// 一律用裸 openat / close：自检本身不能再被自己的 hook 干扰，也不能在 fd 表里留下
// 残留（hooked 那条要手动 release_stream）。
static bool read_maps_snapshot(bool hooked, box_buf_t *out, bool *oom) {
    const int fd = sys_open("/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        return false;
    }
    const bool ok = read_all_from(fd, hooked, out, oom);
    if (hooked) {
        release_stream(fd);
    }
    sys_close(fd);
    return ok;
}

// 不变量：hook 之后出现的每一条区间，必须原封不动地存在于内核的原始视图里。
// 被过滤器隐藏的区间可以“缺席”，但不允许凭空多出一段：扫描器拿到假区间后按
// [start,end) 去读 /proc/pid/mem 会读到自己从没见过的地址。
//
// maps 是活的视图：两次读取之间进程随时可能 mmap/munmap，因此取三份快照 ——
// 原始、hook 后、再原始 —— 只在“两份原始快照里都没有”时才判定为凭空多出。
static bool verify_map_view_impl(void) {
    if (!atomic_load_explicit(&g_installed, memory_order_acquire) ||
        box_hook_slot_get(&g_read) == NULL) {
        return true;
    }
    box_buf_t raw_before = BOX_BUF_INIT;
    box_buf_t hook_view = BOX_BUF_INIT;
    box_buf_t raw_after = BOX_BUF_INIT;
    box_hide_token_list_t raw_tokens = BOX_BUF_INIT;
    box_hide_token_list_t hook_tokens = BOX_BUF_INIT;
    bool result = true;
    bool oom = false;
    char sample[64];

    if (!read_maps_snapshot(false, &raw_before, &oom)) {
        if (oom) {
            // 旧实现里这是 std::bad_alloc，被 verify_map_view() 的 catch 兜住。
            LOGW("map hider: self-check aborted (allocation failure); skipped");
            goto done;
        }
        // 打不开 / 读失败不算失败：避免因为 fd 耗尽之类的环境限制报出假的不一致。
        LOGW("map hider: self-check could not read /proc/self/maps; skipped");
        goto done;
    }
    if (!read_maps_snapshot(true, &hook_view, &oom)) {
        if (oom) {
            LOGW("map hider: self-check aborted (allocation failure); skipped");
            goto done;
        }
        LOGE("map hider: self-check could not read maps through the hook");
        result = false;
        goto done;
    }
    if (!read_maps_snapshot(false, &raw_after, &oom)) {
        if (oom) {
            LOGW("map hider: self-check aborted (allocation failure); skipped");
            goto done;
        }
        LOGW("map hider: self-check could not re-read /proc/self/maps; skipped");
        goto done;
    }

    if (hook_view.size == 0) {
        LOGE("map hider: self-check got an empty maps view through the hook");
        result = false;
        goto done;
    }
    if (raw_before.size == 0 && raw_after.size == 0) {
        LOGE("map hider: self-check got empty raw maps");
        result = false;
        goto done;
    }

    if (!collect_range_tokens(raw_before.data, raw_before.size, &raw_tokens) ||
        !collect_range_tokens(raw_after.data, raw_after.size, &raw_tokens) ||
        !collect_range_tokens(hook_view.data, hook_view.size, &hook_tokens)) {
        LOGW("map hider: self-check aborted (allocation failure); skipped");
        goto done;
    }

    size_t checked = 0;
    size_t fabricated = 0;
    sample[0] = '\0';
    size_t offset = 0;
    while (hook_tokens.data != NULL && offset < hook_tokens.size) {
        const char *token = (const char *)hook_tokens.data + offset;
        ++checked;
        if (!token_list_contains(&raw_tokens, token)) {
            ++fabricated;
            if (sample[0] == '\0') {
                snprintf(sample, sizeof(sample), "%s", token);
            }
        }
        offset += strlen(token) + 1;
    }

    if (fabricated != 0) {
        LOGE("map hider: self-check found %zu fabricated range(s) out of %zu "
             "(first=%s); memory view is inconsistent",
             fabricated, checked, sample);
        result = false;
        goto done;
    }
    LOGI("map hider: self-check ok (%zu ranges, %zu raw)", checked,
         token_list_count(&raw_tokens));

done:
    box_buf_free(&raw_before);
    box_buf_free(&hook_view);
    box_buf_free(&raw_after);
    box_buf_free(&raw_tokens);
    box_buf_free(&hook_tokens);
    return result;
}

// ---------------------------------------------------------------------------
// 安装与对外接口
// ---------------------------------------------------------------------------

int box_hide_install_map_hider(void) {
    pthread_mutex_lock(&g_install_mutex);
    if (atomic_load_explicit(&g_installed, memory_order_acquire)) {
        pthread_mutex_unlock(&g_install_mutex);
        LOGI("map hider already installed");
        return 0;
    }

    // C: 旧实现 new (std::nothrow) std::atomic<MapsStream*>[N]()，这里 calloc + atomic_init。
    _Atomic(box_hide_maps_stream_t *) *table =
            (_Atomic(box_hide_maps_stream_t *) *)calloc((size_t)BOX_HIDE_MAX_TRACKED_FD,
                                                        sizeof(*table));
    if (table == NULL) {
        pthread_mutex_unlock(&g_install_mutex);
        LOGE("map hider: unable to allocate fd table");
        return 0;
    }
    g_streams = table;
    g_fd_capacity = BOX_HIDE_MAX_TRACKED_FD;
    for (int i = 0; i < g_fd_capacity; ++i) {
        atomic_init(&g_streams[i], NULL);
    }

    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (!box_hook_installer_valid(&installer)) {
        pthread_mutex_unlock(&g_install_mutex);
        return 0;
    }

    // read 是核心：没有它就没有 maps 视图改写。
    if (!box_hook_installer_hook(&installer, "read",
                                 (dobby_dummy_func_t)(void (*)(void))&hooked_read, &g_read,
                                 false)) {
        LOGE("map hider: unable to hook read; maps stays unfiltered");
        pthread_mutex_unlock(&g_install_mutex);
        return 0;
    }

    // close / lseek 只是用来维护 fd 缓存，装不上不致命。
    if (box_hook_installer_hook(&installer, "close",
                                (dobby_dummy_func_t)(void (*)(void))&hooked_close, &g_close,
                                false)) {
        atomic_store_explicit(&g_cache_negative, true, memory_order_release);
    } else {
        LOGW("map hider: close hook unavailable; every read will be classified");
    }

    if (!box_hook_installer_hook(&installer, "lseek",
                                 (dobby_dummy_func_t)(void (*)(void))&hooked_lseek, &g_lseek,
                                 false)) {
        LOGW("map hider: lseek hook unavailable; re-read after lseek may be stale");
    }

    atomic_store_explicit(&g_installed, true, memory_order_release);
    LOGI("map hider installed: %zu hooks", box_hook_installer_installed_count(&installer));

    // 装完立刻自检一次：视图里不允许出现原始视图里没有的区间。没有可以降级到的
    // 状态，失败只报错。
    //
    // 自检仍在 install 锁内执行（旧实现的 lock_guard 覆盖整个函数体）：此时
    // g_installed 已置位，并发安装会直接返回，持有这把锁不会挡住任何有用路径；而
    // 自检走的 read 只取 g_mutex，不取 install 锁，因此不会自锁。
    if (!verify_map_view_impl()) {
        LOGE("map hider: self-check failed; memory view is inconsistent");
    }
    pthread_mutex_unlock(&g_install_mutex);
    // C: 旧实现的 Installer 析构函数是空实现（不撤销 hook、不 dlclose），这里同样不调
    //    box_hook_installer_close()。
    return (int)box_hook_installer_installed_count(&installer);
}

bool box_hide_verify_map_view(void) {
    // 自检会拼出整份 maps 文本，分配失败是现实可能。旧实现用 try/catch 兜住异常，
    // C 里分配失败只是 append 返回 false（自检按“跳过”处理），不会跨出去。
    return verify_map_view_impl();
}

void box_hide_set_maps_line_filter(box_hide_maps_line_filter_t filter) {
    atomic_store_explicit(&g_line_filter, filter, memory_order_release);
}

void box_hide_set_read_sink(box_hide_read_sink_t sink) {
    atomic_store_explicit(&g_read_sink, sink, memory_order_release);
}

void box_hide_set_fd_close_sink(box_hide_fd_close_sink_t sink) {
    atomic_store_explicit(&g_fd_close_sink, sink, memory_order_release);
}

bool box_hide_has_map_read_hook(void) {
    return box_hook_slot_get(&g_read) != NULL;
}

bool box_hide_has_fd_close_hook(void) {
    return box_hook_slot_get(&g_close) != NULL;
}
