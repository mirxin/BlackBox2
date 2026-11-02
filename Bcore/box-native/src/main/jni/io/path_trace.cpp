#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

#include <atomic>

#include "io_util.h"
#include "path_trace.h"
#include "redirect.h"
#include "syscall_util.h"

// 映射轨迹实现。关闭时每条记录只花一次原子读；
// 打开后写 <internal_prefix>/path_trace.log，失败也不影响被 hook 的调用。
namespace box::io {
namespace {

constexpr int kTraceLineLimit = 20000;

// 缓冲放 .bss 而不是线程局部：这是纯诊断代码，不值得给每个线程多加十几 KB。
struct TraceScratch {
    char log_path[PATH_MAX];
    char line[PATH_MAX * 2 + 96];
};

TraceScratch g_scratch{};
std::atomic<bool> g_scratch_busy{false};
std::atomic<bool> g_enabled{false};
std::atomic<int> g_trace_fd{-1};
std::atomic<int> g_trace_lines{0};

int open_trace_file() {
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr || config->internal_prefix[0] == '\0') {
        return -1;
    }

    FixedBuffer writer{g_scratch.log_path, sizeof(g_scratch.log_path)};
    writer.append(config->internal_prefix);
    writer.append("/path_trace.log");
    if (!writer.ok) {
        return -1;
    }
    return sys_open(g_scratch.log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
}

int trace_fd() {
    const int cached = g_trace_fd.load(std::memory_order_acquire);
    if (cached >= 0) {
        return cached;
    }

    const int opened = open_trace_file();
    if (opened < 0) {
        return -1;
    }
    // 并发创建时只保留先发布的 fd，后到的立刻关掉，避免持续泄漏。
    int expected = -1;
    if (g_trace_fd.compare_exchange_strong(expected, opened, std::memory_order_acq_rel,
                                           std::memory_order_acquire)) {
        return opened;
    }
    sys_close(opened);
    return expected;
}

void write_record(const char *op, const char *from, const char *to) {
    const int fd = trace_fd();
    if (fd < 0) {
        return;
    }

    FixedBuffer writer{g_scratch.line, sizeof(g_scratch.line)};
    char number[24];

    writer.append("pid=");
    format_decimal(getpid(), number, sizeof(number));
    writer.append(number);
    writer.append(" op=");
    writer.append(op != nullptr ? op : "?");
    writer.append(" from=");
    writer.append(from != nullptr ? from : "(null)");
    writer.append(" to=");
    writer.append(to != nullptr ? to : "(unmapped)");
    writer.append_char('\n');

    if (writer.ok && writer.length > 0) {
        const ssize_t ignored = write(fd, g_scratch.line, writer.length);
        (void) ignored;
        g_trace_lines.fetch_add(1, std::memory_order_relaxed);
    }
}

}  // namespace

void set_path_trace_enabled(bool enabled) {
    g_enabled.store(enabled, std::memory_order_release);
}

void trace_path_map(const char *op, const char *from, const char *to) {
    if (!g_enabled.load(std::memory_order_acquire)) {
        return;
    }
    if (g_trace_lines.load(std::memory_order_relaxed) >= kTraceLineLimit) {
        return;
    }
    // 缓冲是进程共享的：被占用时直接丢这条记录，绝不等待。
    if (g_scratch_busy.exchange(true, std::memory_order_acquire)) {
        return;
    }

    // 调用方（可能是 vfork 子进程里的 open）依赖 errno，这里必须原样还回去。
    const int saved_errno = errno;
    write_record(op, from, to);
    errno = saved_errno;

    g_scratch_busy.store(false, std::memory_order_release);
}

}  // namespace box::io
