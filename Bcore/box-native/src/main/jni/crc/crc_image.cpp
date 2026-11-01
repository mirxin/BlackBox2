#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_image.h"

#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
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
#include "syscall/syscall_scan.h"

namespace box::crc {
namespace {

// 单个模块文件上限。真实的 libc/libart 都在 2MB 上下，256MB 只是防御性上限，
// 避免被一个畸形的 dlpi_name 指到超大文件时把地址空间吃光。
constexpr uint64_t kMaxImageBytes = 256ull * 1024 * 1024;

struct ModuleFilter {
    bool all = false;
    // 允许按 basename 或完整路径匹配。数量很小（默认两个），用 vector 即可，
    // 只会在安装阶段被读。
    std::vector<std::string> names;
};

ImageRange g_ranges[kMaxImageRanges];
std::atomic<size_t> g_range_count{0};

ImageModule g_modules[kMaxImageModules];
std::atomic<size_t> g_module_count{0};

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

// 路径是否等于模块路径（允许 maps 里的 " (deleted)" 后缀）。
// 按模块路径长度做前缀比较，避免走 strlen 两次。
bool path_equals_module(const char *path, const char *module_path) {
    const size_t length = strlen(module_path);
    if (length == 0 || strncmp(path, module_path, length) != 0) {
        return false;
    }
    const char *rest = path + length;
    return *rest == '\0' || strcmp(rest, " (deleted)") == 0;
}

struct ScanState {
    const ModuleFilter *filter = nullptr;
    size_t ranges = 0;
    size_t modules = 0;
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

    // dl_iterate_phdr 正常只会给出每个已加载对象一次；不同 namespace 里的同名
    // 文件可能被给到多次，按路径去重，避免同一文件被索引两遍。
    // 注意这里不能用 g_module_count：它要等遍历结束才发布，只能用本次遍历已
    // 收集到的数量。
    for (size_t i = 0; i < state->modules; ++i) {
        if (strcmp(g_modules[i].path, path) == 0) {
            return 0;
        }
    }

    if (state->modules >= kMaxImageModules) {
        LOGW("crc: module table full, %s skipped", path);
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

    const size_t module_index = state->modules;
    size_t added = 0;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) &ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD) {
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
        if (state->ranges >= kMaxImageRanges) {
            LOGW("crc: range table full, %s partially indexed", path);
            break;
        }
        ImageRange &range = g_ranges[state->ranges];
        range.begin = static_cast<uintptr_t>(info->dlpi_addr) + static_cast<uintptr_t>(ph.p_vaddr);
        range.end = range.begin + static_cast<uintptr_t>(ph.p_memsz);
        range.file_offset = static_cast<uintptr_t>(ph.p_offset);
        range.file_size = static_cast<size_t>(ph.p_filesz);
        range.module = module_index;
        // 可写段也进索引：自读还原跳过它，但“磁盘 -> 内存”的镜像文件要用活内存
        // 覆盖它（否则检测方从镜像文件里读到的 GOT 是未重定位的旧值）。
        range.writable = (ph.p_flags & PF_W) != 0;
        ++state->ranges;
        ++added;
    }

    if (added == 0) {
        raw_close(fd);
        return 0;
    }

    ImageModule &module = g_modules[module_index];
    snprintf(module.name, sizeof(module.name), "%s", path_basename(path));
    snprintf(module.path, sizeof(module.path), "%s", path);
    module.base = static_cast<uintptr_t>(info->dlpi_addr);
    module.file_size = image_size;
    module.dev = static_cast<uint64_t>(st.st_dev);
    module.ino = static_cast<uint64_t>(st.st_ino);
    // 索引建好就关掉 fd：不保留任何“大小等于 libc 的常开文件描述符”。
    raw_close(fd);
    ++state->modules;

    LOGD("crc: indexed %zu PT_LOAD range(s) from %s", added, path);
    return 0;
}

// 安装阶段把目标模块在 maps / dl_iterate_phdr 里的所有映射打出来。
//
// 检测方（以及本模块的 README）都会把“同一 libc 出现多条 offset==0 的映射”
// 当成重复加载的强信号；这里把地址、偏移、权限逐条写进日志，出现多余映射时
// 能直接看出是谁、在哪一段，而不是只看到一句“CRC 不一致”。
struct PhdrProbe {
    const char *path = nullptr;
    uintptr_t addr = 0;
    bool found = false;
};

int probe_phdr(struct dl_phdr_info *info, size_t, void *data) {
    auto *probe = static_cast<PhdrProbe *>(data);
    if (info == nullptr || info->dlpi_name == nullptr || probe == nullptr) {
        return 0;
    }
    if (strcmp(info->dlpi_name, probe->path) != 0) {
        return 0;
    }
    probe->addr = static_cast<uintptr_t>(info->dlpi_addr);
    probe->found = true;
    return 1;
}

void log_module_mappings() {
    const size_t modules = g_module_count.load(std::memory_order_acquire);
    const size_t ranges = g_range_count.load(std::memory_order_acquire);
    if (modules == 0) {
        return;
    }

    size_t entries[kMaxImageModules] = {};
    size_t ranges_per_module[kMaxImageModules] = {};
    for (size_t i = 0; i < ranges; ++i) {
        if (g_ranges[i].module < modules) {
            ++ranges_per_module[g_ranges[i].module];
        }
    }

    box::syscall_hook::for_each_maps_entry([&](const box::syscall_hook::MapsEntry &entry) {
        if (entry.path[0] != '/') {
            return true;
        }
        // 只按 basename 比：同一文件的不同路径写法（/system 软链、/apex 真身、
        // 检查方自己拷贝出来的副本）都要打出来，否则“多一条映射”只知其然。
        const std::string stripped = box::syscall_hook::strip_deleted_suffix(entry.path);
        const char *name = box::syscall_hook::basename_of(stripped.c_str());
        for (size_t i = 0; i < modules; ++i) {
            if (strcmp(name, g_modules[i].name) != 0) {
                continue;
            }
            ++entries[i];
            LOGI("crc: maps %s [%#" PRIxPTR "-%#" PRIxPTR "] off=%#" PRIx64 " perm=%s path=%s",
                 g_modules[i].name, entry.start, entry.end,
                 static_cast<uint64_t>(entry.offset), entry.perm, entry.path);
            break;
        }
        return true;
    });

    for (size_t i = 0; i < modules; ++i) {
        PhdrProbe probe;
        probe.path = g_modules[i].path;
        dl_iterate_phdr(probe_phdr, &probe);
        LOGI("crc: module %s: maps entries=%zu, indexed ranges=%zu, maps base=%#" PRIxPTR
             ", phdr base=%#" PRIxPTR "%s",
             g_modules[i].name, entries[i], ranges_per_module[i], g_modules[i].base, probe.addr,
             probe.found ? "" : " (not in dl_iterate_phdr)");
        if (entries[i] > 1) {
            // 检测方把“同一模块出现多条 offset==0 映射”当成重复加载的强信号。
            LOGW("crc: %s has %zu maps entries; the detector may flag duplicate mappings",
                 g_modules[i].name, entries[i]);
        }
    }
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

    // 先发布模块表，再发布区间表：读者以区间数量为“已就绪”的门闩。
    g_module_count.store(state.modules, std::memory_order_release);
    g_range_count.store(state.ranges, std::memory_order_release);
    LOGI("crc: %zu PT_LOAD range(s) prepared from %zu module(s)", state.ranges, state.modules);
    log_module_mappings();
    return state.ranges;
}

size_t image_range_count() {
    return g_range_count.load(std::memory_order_acquire);
}

size_t image_module_count() {
    return g_module_count.load(std::memory_order_acquire);
}

const ImageModule *image_module_at(size_t index) {
    if (index >= g_module_count.load(std::memory_order_acquire)) {
        return nullptr;
    }
    return &g_modules[index];
}

const ImageRange *image_ranges(size_t *count) {
    const size_t total = g_range_count.load(std::memory_order_acquire);
    if (count != nullptr) {
        *count = total;
    }
    return total != 0 ? g_ranges : nullptr;
}

size_t find_image_module(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return SIZE_MAX;
    }
    const size_t count = g_module_count.load(std::memory_order_acquire);
    for (size_t i = 0; i < count; ++i) {
        if (path_equals_module(path, g_modules[i].path)) {
            return i;
        }
    }
    return SIZE_MAX;
}

size_t find_image_module_by_identity(uint64_t dev, uint64_t ino) {
    if (dev == 0 || ino == 0) {
        return SIZE_MAX;
    }
    const size_t count = g_module_count.load(std::memory_order_acquire);
    for (size_t i = 0; i < count; ++i) {
        if (g_modules[i].dev == dev && g_modules[i].ino == ino) {
            return i;
        }
    }
    return SIZE_MAX;
}

namespace {

// 从 fd 读满 [offset, offset+length)。EINTR 重试，短读继续补。
bool pread_full(int fd, uint64_t offset, void *buffer, size_t length) {
    auto *cursor = static_cast<uint8_t *>(buffer);
    size_t done = 0;
    while (done < length) {
        const long got = syscall(__NR_pread64, fd, cursor + done,
                                 length - done, static_cast<off_t>(offset + done));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (got == 0) {
            return false;
        }
        done += static_cast<size_t>(got);
    }
    return true;
}

}  // namespace

ImageReader::~ImageReader() {
    close();
}

bool ImageReader::open(size_t module_index) {
    close();
    if (module_index >= g_module_count.load(std::memory_order_acquire)) {
        return false;
    }
    fd_ = raw_open_readonly(g_modules[module_index].path);
    return fd_ >= 0;
}

bool ImageReader::read(uint64_t offset, void *buffer, size_t length) {
    if (buffer == nullptr || length == 0) {
        return true;
    }
    if (fd_ < 0) {
        return false;
    }
    return pread_full(fd_, offset, buffer, length);
}

void ImageReader::close() {
    if (fd_ >= 0) {
        raw_close(fd_);
        fd_ = -1;
    }
}

bool ImageReader::is_open() const {
    return fd_ >= 0;
}

int ImageReader::native_fd() const {
    return fd_;
}

bool read_image_bytes(size_t module_index, uint64_t offset, void *buffer, size_t length) {
    if (buffer == nullptr || length == 0) {
        return true;
    }
    if (module_index >= g_module_count.load(std::memory_order_acquire)) {
        return false;
    }

    // 按需打开：不保留常开 fd（见 ImageModule 的注释）。调用点都在非信号上下文，
    // 一次 open/close 的开销远小于被完整性检测抓到“常开的 libc fd”。
    const int fd = raw_open_readonly(g_modules[module_index].path);
    if (fd < 0) {
        return false;
    }
    const bool ok = pread_full(fd, offset, buffer, length);
    raw_close(fd);
    return ok;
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
    for (size_t i = first_range_after(address, count); i < count; ++i) {
        if (g_ranges[i].begin >= end) {
            break;
        }
        if (address < g_ranges[i].end && !g_ranges[i].writable) {
            return true;
        }
    }
    return false;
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

    // 一次读取常常横跨同一个模块的好几个 PT_LOAD 区间；把它们合并成一次
    // pread（同一 fd 上顺序读，内核预读能接上）之外，至少不要每段都
    // open/pread/close 一遍。
    ImageReader reader;
    size_t reader_module = SIZE_MAX;

    auto *dst = static_cast<uint8_t *>(buffer);
    for (size_t i = lo; i < count; ++i) {
        const ImageRange &range = g_ranges[i];
        if (range.begin >= end) {
            break;
        }
        if (range.writable) {
            // 可写段（GOT/.data）运行期内容与磁盘不同，替换会破坏语义。
            continue;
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
            if (reader_module != range.module) {
                reader_module = range.module;
                if (!reader.open(range.module)) {
                    memset(out, 0, copy);
                    if (copy < static_cast<size_t>(stop - start)) {
                        memset(out + copy, 0, static_cast<size_t>(stop - start) - copy);
                    }
                    continue;
                }
            }
            // 磁盘字节按需 pread：本模块在 maps 里不留任何模块路径映射。
            if (!reader.read(static_cast<uint64_t>(range.file_offset) + delta, out, copy)) {
                memset(out, 0, copy);
            }
        }
        if (copy < static_cast<size_t>(stop - start)) {
            // p_memsz 比 p_filesz 大的部分（.bss 尾部）在磁盘上是零。
            memset(out + copy, 0, static_cast<size_t>(stop - start) - copy);
        }
    }
}

}  // namespace box::crc
