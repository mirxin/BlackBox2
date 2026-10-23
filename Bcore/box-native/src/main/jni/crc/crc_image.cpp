#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_image.h"

#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "log.h"

namespace box::crc {
namespace {

// 单个模块文件上限。真实的 libc/libart 都在 2MB 上下，256MB 只是防御性上限，
// 避免被一个畸形的 dlpi_name 指到超大文件时把地址空间吃光。
constexpr uint64_t kMaxImageBytes = 256ull * 1024 * 1024;

// 区间表是静态定长的：安装完成后它就是只读的，读热路径上不上锁、不分配。
constexpr size_t kMaxRanges = 768;

struct ImageRange {
    uintptr_t begin = 0;        // 运行期虚拟地址
    uintptr_t end = 0;          // begin + p_memsz
    uintptr_t file_offset = 0;  // 该段在文件中的偏移（p_offset）
    size_t file_size = 0;       // 该段在文件中实际存在的字节数（p_filesz）
    const uint8_t *file_base = nullptr;  // 整个模块文件的只读映射
};

struct ModuleFilter {
    bool all = false;
    // 允许按 basename 或完整路径匹配。数量很小（默认两个），用 vector 即可，
    // 只会在安装阶段被读。
    std::vector<std::string> names;
};

ImageRange g_ranges[kMaxRanges];
std::atomic<size_t> g_range_count{0};

// 保存文件映射的基址。映射故意不释放：区间表直接引用这些地址，进程生命周期内
// 都需要有效。
void *g_images[64] = {};
size_t g_image_count = 0;

bool equals_ignore_case(const char *a, const char *b) {
    if (a == nullptr || b == nullptr) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = static_cast<char>(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = static_cast<char>(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

ModuleFilter load_filter() {
    ModuleFilter filter;
    const char *env = getenv("BOX_CRC_MODULES");
    std::string spec = (env != nullptr && env[0] != '\0') ? env : "libc.so,libart.so";
    if (spec == "all" || spec == "*") {
        filter.all = true;
        return filter;
    }
    size_t start = 0;
    while (start <= spec.size()) {
        const size_t comma = spec.find(',', start);
        const size_t end = comma == std::string::npos ? spec.size() : comma;
        std::string item = spec.substr(start, end - start);
        // 去掉空白
        size_t first = item.find_first_not_of(" \t");
        size_t last = item.find_last_not_of(" \t");
        if (first != std::string::npos) {
            filter.names.push_back(item.substr(first, last - first + 1));
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return filter;
}

bool module_wanted(const ModuleFilter &filter, const char *path) {
    if (filter.all) {
        return true;
    }
    const char *base = path_basename(path);
    for (const std::string &name : filter.names) {
        if (equals_ignore_case(name.c_str(), base) || strcmp(name.c_str(), path) == 0) {
            return true;
        }
    }
    return false;
}

// 裸 openat：io 模块已经 hook 了 libc 的 open/openat，这里必须绕过它，
// 否则我们拿到的可能是被重定向过的文件。
int raw_open_readonly(const char *path) {
    return static_cast<int>(syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC));
}

bool raw_fstat(int fd, struct stat *st) {
    return syscall(__NR_fstat, fd, st) == 0;
}

void raw_close(int fd) {
    syscall(__NR_close, fd);
}

struct ScanState {
    const ModuleFilter *filter = nullptr;
    size_t ranges = 0;
};

// 为单个模块建立索引。返回 0 继续遍历。
int collect_module(struct dl_phdr_info *info, size_t, void *data) {
    auto *state = static_cast<ScanState *>(data);
    if (state == nullptr || info == nullptr || info->dlpi_phdr == nullptr || info->dlpi_phnum == 0) {
        return 0;
    }

    char path[PATH_MAX];
    path[0] = '\0';
    const char *name = info->dlpi_name;
    if (name != nullptr && name[0] == '/') {
        const int written = snprintf(path, sizeof(path), "%s", name);
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(path)) {
            return 0;
        }
    } else if (name != nullptr && name[0] != '\0') {
        // [vdso] / [vvar] / [anon:...] 之类，没有对应的磁盘文件。
        return 0;
    } else {
        // 主可执行文件：默认白名单里不会出现它，只有 all 模式才需要。
        if (!state->filter->all) {
            return 0;
        }
        const long n = syscall(__NR_readlinkat, AT_FDCWD, "/proc/self/exe", path, sizeof(path) - 1);
        if (n <= 0) {
            return 0;
        }
        path[n] = '\0';
    }

    if (!module_wanted(*state->filter, path)) {
        return 0;
    }

    const int fd = raw_open_readonly(path);
    if (fd < 0) {
        LOGW("crc: open %s failed: %s", path, strerror(errno));
        return 0;
    }
    struct stat st {};
    if (!raw_fstat(fd, &st) || st.st_size <= 0) {
        raw_close(fd);
        return 0;
    }
    if (static_cast<uint64_t>(st.st_size) > kMaxImageBytes) {
        LOGW("crc: %s too large (%" PRIu64 " bytes), skipped", path, static_cast<uint64_t>(st.st_size));
        raw_close(fd);
        return 0;
    }
    const size_t image_size = static_cast<size_t>(st.st_size);
    void *base = mmap(nullptr, image_size, PROT_READ, MAP_PRIVATE, fd, 0);
    raw_close(fd);
    if (base == MAP_FAILED) {
        LOGW("crc: mmap %s failed: %s", path, strerror(errno));
        return 0;
    }

    size_t added = 0;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) &ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD) {
            continue;
        }
        // 可写段运行期内容（GOT/数据）本来就和磁盘不同，替换会破坏语义。
        if ((ph.p_flags & PF_W) != 0) {
            continue;
        }
        if (ph.p_memsz == 0 || ph.p_filesz == 0) {
            continue;
        }
        if (static_cast<uint64_t>(ph.p_offset) > static_cast<uint64_t>(st.st_size)) {
            continue;
        }
        if (static_cast<uint64_t>(ph.p_filesz) >
            static_cast<uint64_t>(st.st_size) - static_cast<uint64_t>(ph.p_offset)) {
            // 文件被截断，索引不可信，整段丢弃。
            LOGW("crc: %s PT_LOAD beyond EOF, skipped", path);
            continue;
        }
        if (state->ranges >= kMaxRanges) {
            LOGW("crc: range table full, %s partially indexed", path);
            break;
        }
        ImageRange &range = g_ranges[state->ranges];
        range.begin = static_cast<uintptr_t>(info->dlpi_addr) + static_cast<uintptr_t>(ph.p_vaddr);
        range.end = range.begin + static_cast<uintptr_t>(ph.p_memsz);
        range.file_offset = static_cast<uintptr_t>(ph.p_offset);
        range.file_size = static_cast<size_t>(ph.p_filesz);
        range.file_base = static_cast<const uint8_t *>(base);
        ++state->ranges;
        ++added;
    }

    if (added == 0) {
        munmap(base, image_size);
        return 0;
    }
    if (g_image_count < sizeof(g_images) / sizeof(g_images[0])) {
        g_images[g_image_count++] = base;
    }
    LOGD("crc: indexed %zu read-only range(s) from %s", added, path);
    return 0;
}

}  // namespace

size_t prepare_images() {
    // 允许重复调用：只有第一次会真正建立索引（crc_init 用 InstallOnce 保证，
    // 这里再加一道防御，避免清空已发布的热路径数据）。
    const size_t existing = g_range_count.load(std::memory_order_acquire);
    if (existing != 0) {
        return existing;
    }

    const ModuleFilter filter = load_filter();
    ScanState state;
    state.filter = &filter;
    dl_iterate_phdr(collect_module, &state);

    if (state.ranges == 0) {
        return 0;
    }

    std::sort(g_ranges, g_ranges + state.ranges, [](const ImageRange &a, const ImageRange &b) {
        return a.begin < b.begin;
    });

    g_range_count.store(state.ranges, std::memory_order_release);
    LOGI("crc: %zu read-only range(s) prepared from disk images", state.ranges);
    return state.ranges;
}

size_t image_range_count() {
    return g_range_count.load(std::memory_order_acquire);
}

namespace {

// 返回第一个 end > address 的区间下标。
size_t first_range_after(uintptr_t address, size_t count) {
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (g_ranges[mid].end <= address) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

}  // namespace

bool touches_image(uintptr_t address, size_t length) {
    if (length == 0) {
        return false;
    }
    const size_t count = g_range_count.load(std::memory_order_acquire);
    if (count == 0) {
        return false;
    }
    const uintptr_t end = address + length;
    if (end < address) {
        return false;
    }
    const size_t index = first_range_after(address, count);
    return index < count && g_ranges[index].begin < end;
}

void sanitize_memory(uintptr_t address, void *buffer, size_t length) {
    if (buffer == nullptr || length == 0) {
        return;
    }
    const size_t count = g_range_count.load(std::memory_order_acquire);
    if (count == 0) {
        return;
    }
    const uintptr_t end = address + length;
    if (end < address) {
        return;
    }

    const size_t lo = first_range_after(address, count);

    auto *dst = static_cast<uint8_t *>(buffer);
    for (size_t i = lo; i < count; ++i) {
        const ImageRange &range = g_ranges[i];
        if (range.begin >= end) {
            break;
        }
        const uintptr_t start = std::max(address, range.begin);
        const uintptr_t stop = std::min(end, range.end);
        if (start >= stop) {
            continue;
        }
        const uintptr_t delta = start - range.begin;
        size_t available = 0;
        if (delta < static_cast<uintptr_t>(range.file_size)) {
            available = range.file_size - static_cast<size_t>(delta);
        }
        size_t copy = static_cast<size_t>(stop - start);
        if (copy > available) {
            copy = available;
        }
        uint8_t *out = dst + (start - address);
        if (copy != 0) {
            memcpy(out, range.file_base + range.file_offset + static_cast<size_t>(delta), copy);
        }
        if (copy < static_cast<size_t>(stop - start)) {
            // p_memsz 比 p_filesz 大的部分（.bss 尾部）在磁盘上是零。
            memset(out + copy, 0, static_cast<size_t>(stop - start) - copy);
        }
    }
}

}  // namespace box::crc
