#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <elf.h>
#include <sched.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "log.h"
#include "syscall/syscall.h"

namespace box {
namespace {

using ImageRange = Crc::ImageRange;
using ImageModule = Crc::ImageModule;

// 单个模块文件上限。真实 libc/libart 都在 2MB 上下，256MB 只是防御性上限，
// 避免被一个畸形的 dlpi_name 指到超大文件时把地址空间吃光。
constexpr uint64_t kMaxImageBytes = 256ull * 1024 * 1024;

// 目标模块固定为这个集合（BOX_CRC_MODULES 环境变量已随依赖清理移除）。
constexpr const char *kTargetModules[] = {"libc.so", "libart.so"};

// 索引发布表。
//
// 区间表要支持运行期追加模块（svcbridge 每插桩一个应用 so 就把它注册进来，否则
// 它的可执行段与磁盘不一致，检测方一比对就命中），因此是不可变快照 + 多缓冲轮换
// 发布：
//   - 热路径（touches_image / sanitize_memory）只做几次原子操作加一次原子自减，
//     不加锁、不分配、不发系统调用；
//   - 写者（prepare_images / add_image_module）持 g_table_mutex，挑一块“当前不是
//     活动表、且读者计数为 0”的缓冲区写完再切换活动下标；
//   - 读者按缓冲区各自计数，写者永远不覆盖正被读的那块。
//
// 为什么不是两块：读者持护栏期间要跑 pread，一个模块几十 MB 时可能持续几十毫秒。
// 双缓冲只有“活动”和“另一块”，写者等不到读者退出就只能二选一：要么一直等到读者
// 结束（hook 路径上长时间阻塞），要么带着未归零的计数覆盖（读者读到半张表）。三块
// 缓冲把两种坏选择都去掉了——最坏情况只是本次发布放弃。
//
// 表放在 .bss，不动态分配：检测方会扫堆上的异常对象，少一次分配少一处证据。
struct ImageTable {
    ImageRange ranges[Crc::kMaxImageRanges];
    size_t range_count;
    ImageModule modules[Crc::kMaxImageModules];
    size_t module_count;
};

constexpr size_t kTableCount = 3;

ImageTable g_tables[kTableCount];
std::atomic<size_t> g_active_table{0};
// 每个缓冲区一套读者计数：写者据此判断哪块可以安全改写。
std::atomic<uint32_t> g_reader_count[kTableCount] = {};
std::mutex g_table_mutex;
std::atomic<size_t> g_generation{0};

// 写者的草稿缓冲。ImageTable 有几百 KB（64×PATH_MAX + 768 个区间），不能放栈上
// （hook 路径栈预算按几百 KB 算）。放在 .bss 里由 g_table_mutex 保护。
ImageTable g_draft;

const ImageTable &active_table() {
    return g_tables[g_active_table.load(std::memory_order_acquire)];
}

// 热路径读者护栏：保证写者不会在读者使用期间覆盖它正在读的那块缓冲区。代价是两次
// 原子自增/自减加三次原子读（无锁、无系统调用）。
class TableRead {
public:
    TableRead() {
        // 顺序很重要：先挑缓冲区再自增，自增之后复查活动下标没变才算拿到。若复查时
        // 活动表已经换块，说明刚才自增的那块可能正被写者改写，立刻退回计数并重来。
        //
        // 复查还要比 generation：只比下标会有 ABA —— 读者在两行之间被抢占，写者连发
        // 三次发布把活动下标转了一圈又回到同一块（并在这期间写了它），单看下标就以
        // 为“没变”。
        //
        // 重来条件只在“自增的瞬间恰好有人发布”时成立，正常路径一次就过。攒够若干次
        // 仍然没拿到时让出 CPU，避免和巡检线程在同一核上互相顶着跑。
        for (int retry = 0;; ++retry) {
            size_t index = g_active_table.load(std::memory_order_acquire);
            size_t generation = g_generation.load(std::memory_order_acquire);
            g_reader_count[index].fetch_add(1, std::memory_order_acq_rel);
            if (g_active_table.load(std::memory_order_acquire) == index &&
                g_generation.load(std::memory_order_acquire) == generation) {
                index_ = index;
                table_ = &g_tables[index];
                return;
            }
            g_reader_count[index].fetch_sub(1, std::memory_order_acq_rel);
            if ((retry & 15) == 15) {
                sched_yield();
            }
        }
    }

    ~TableRead() {
        g_reader_count[index_].fetch_sub(1, std::memory_order_acq_rel);
    }

    TableRead(const TableRead &) = delete;
    TableRead &operator=(const TableRead &) = delete;

    const ImageTable &table() const {
        return *table_;
    }

private:
    const ImageTable *table_ = nullptr;
    size_t index_ = 0;
};

// 等某一块缓冲区的读者退出。读者在 pread 期间可能持有很久，所以只做有界等待：超时
// 就报告“这块现在不能用”，由调用方换一块，绝不无界阻塞在 hook 路径上。上界约
// 2000 轮自旋 + 20×2ms ≈ 45ms。
bool wait_for_table_readers(size_t index) {
    for (int round = 0; round < 2000; ++round) {
        if (g_reader_count[index].load(std::memory_order_acquire) == 0) {
            return true;
        }
        if ((round & 63) == 0) {
            sched_yield();
        }
    }
    for (int round = 0; round < 20; ++round) {
        if (g_reader_count[index].load(std::memory_order_acquire) == 0) {
            return true;
        }
        struct timespec pause {
            0, 2000000
        };
        syscall(__NR_nanosleep, &pause, nullptr);
    }
    return g_reader_count[index].load(std::memory_order_acquire) == 0;
}

// 把 draft 发布成新的活动表。调用方必须已持有 g_table_mutex。返回 false 表示所有
// 候选缓冲区都正被读者长期占用，本次发布放弃（调用方保留 draft，下一轮再试；宁可
// 少索引一个模块，也不要让读者读到写了一半的表）。
bool publish_table(const ImageTable &draft) {
    size_t active = g_active_table.load(std::memory_order_acquire);
    // 候选只从“非活动”缓冲区里挑：活动表是读者随时可能进来的那块，永远不能当作写
    // 目标（step 从 1 起、到 kTableCount-1 止，正好绕开 active）。
    for (size_t attempt = 0; attempt < 2; ++attempt) {
        for (size_t step = 1; step < kTableCount; ++step) {
            size_t candidate = (active + step) % kTableCount;
            if (g_reader_count[candidate].load(std::memory_order_acquire) != 0) {
                continue;
            }
            if (!wait_for_table_readers(candidate)) {
                continue;
            }
            g_tables[candidate] = draft;
            g_active_table.store(candidate, std::memory_order_release);
            g_generation.fetch_add(1, std::memory_order_release);
            return true;
        }
        sched_yield();
    }
    return false;
}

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

bool module_wanted(const char *path) {
    const char *base = path_basename(path);
    for (const char *name : kTargetModules) {
        if (equals_ignore_case(name, base) || strcmp(name, path) == 0) {
            return true;
        }
    }
    return false;
}

// 裸 openat：io 模块已经 hook 了 libc 的 open/openat，这里必须绕过它，否则拿到的
// 可能是被重定向过的文件。
int raw_open_readonly(const char *path) {
    return static_cast<int>(syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC));
}

bool raw_fstat(int fd, struct stat *st) {
    return syscall(__NR_fstat, fd, st) == 0;
}

void raw_close(int fd) {
    syscall(__NR_close, fd);
}

bool pread_full(int fd, uint64_t offset, void *buffer, size_t length);

// 路径是否等于模块路径（允许 maps 里的 " (deleted)" 后缀）。按模块路径长度做前缀
// 比较，避免走两次 strlen。
bool path_equals_module(const char *path, const char *module_path) {
    size_t length = strlen(module_path);
    if (length == 0 || strncmp(path, module_path, length) != 0) {
        return false;
    }
    const char *rest = path + length;
    return *rest == '\0' || strcmp(rest, " (deleted)") == 0;
}

struct LoadBiasContext {
    const char *path;
    uintptr_t found;
};

// 从 /proc/self/maps 求一个已加载模块的 load bias。
//
// 为什么不用 dl_iterate_phdr：追加索引发生在巡检线程里，此刻 dlopen 可能正在进行，
// linker 的 phdr 结构尚未完成发布（会拿到 dlpi_addr=0 或者半截表）。maps 里那条
// offset==0 的映射起点就等于 ELF 头地址，也就是 load bias；这是内核视角的事实，不受
// linker 状态影响。
//
// 匹配按路径做（容忍 "(deleted)" 后缀），并要求 offset==0：只有 offset==0 的那条映射
// 起点才是 ELF 头，其余 PT_LOAD 映射的起点都是 base+vaddr。
bool visit_load_bias(const Syscall::MapsEntry &entry, void *context) {
    LoadBiasContext *load = static_cast<LoadBiasContext *>(context);
    if (entry.path[0] != '/') {
        return true;
    }
    std::string stripped = Syscall::strip_deleted_suffix(entry.path);
    if (!path_equals_module(stripped.c_str(), load->path)) {
        return true;
    }
    if (entry.offset != 0) {
        return true;
    }
    load->found = static_cast<uintptr_t>(entry.start);
    return false;  // 找到了，停止遍历
}

uintptr_t module_load_bias(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return 0;
    }
    LoadBiasContext load{path, 0};
    Syscall::for_each_maps_entry(&visit_load_bias, &load);
    return load.found;
}

struct ScanState {
    // 遍历结果先写进草稿表，全部收集完再一次性发布：读者在任何时刻看到的都是一张
    // 自洽的表，不会看到“模块已加、区间还没填”的中间态。
    ImageTable *draft;
};

// 为单个模块建立索引。
int collect_module(struct dl_phdr_info *info, size_t, void *data) {
    ScanState *state = static_cast<ScanState *>(data);
    if (state == nullptr || info == nullptr || info->dlpi_phdr == nullptr || info->dlpi_phnum == 0) {
        return 0;
    }

    // dlpi_name 为空表示主可执行文件、"/xxx" 之外的写法是 [vdso]/[anon:...] 一类，
    // 两者都没有对应的磁盘模块文件。
    const char *name = info->dlpi_name;
    if (name == nullptr || name[0] != '/') {
        return 0;
    }

    char path[PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s", name);
    if (written <= 0 || static_cast<size_t>(written) >= sizeof(path)) {
        return 0;
    }
    if (!module_wanted(path)) {
        return 0;
    }

    // 不同 namespace 里的同名文件可能被 dl_iterate_phdr 给到多次，按路径去重。
    ImageTable &draft = *state->draft;
    for (size_t i = 0; i < draft.module_count; ++i) {
        if (strcmp(draft.modules[i].path, path) == 0) {
            return 0;
        }
    }

    if (draft.module_count >= Crc::kMaxImageModules) {
        LOGW("crc: module table full, %s skipped", path);
        return 0;
    }

    int fd = raw_open_readonly(path);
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
        LOGW("crc: %s too large (%" PRIu64 " bytes), skipped", path,
             static_cast<uint64_t>(st.st_size));
        raw_close(fd);
        return 0;
    }
    size_t image_size = static_cast<size_t>(st.st_size);

    size_t module_index = draft.module_count;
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
        if (draft.range_count >= Crc::kMaxImageRanges) {
            LOGW("crc: range table full, %s partially indexed", path);
            break;
        }
        ImageRange &range = draft.ranges[draft.range_count];
        range.begin = static_cast<uintptr_t>(info->dlpi_addr) + static_cast<uintptr_t>(ph.p_vaddr);
        range.end = range.begin + static_cast<uintptr_t>(ph.p_memsz);
        range.file_offset = static_cast<uintptr_t>(ph.p_offset);
        range.file_size = static_cast<size_t>(ph.p_filesz);
        range.module = module_index;
        // 可写段也进索引：自读还原跳过它，但“磁盘 -> 内存”的镜像文件要用活内存
        // 覆盖它（否则检测方从镜像文件里读到的 GOT 是未重定位的旧值）。
        range.writable = (ph.p_flags & PF_W) != 0;
        ++draft.range_count;
        ++added;
    }

    if (added == 0) {
        raw_close(fd);
        return 0;
    }

    ImageModule &module = draft.modules[module_index];
    snprintf(module.name, sizeof(module.name), "%s", path_basename(path));
    snprintf(module.path, sizeof(module.path), "%s", path);
    module.base = static_cast<uintptr_t>(info->dlpi_addr);
    module.file_size = image_size;
    module.dev = static_cast<uint64_t>(st.st_dev);
    module.ino = static_cast<uint64_t>(st.st_ino);
    // 索引建好就关掉 fd：不保留任何“大小等于 libc 的常开文件描述符”。
    raw_close(fd);
    ++draft.module_count;

    LOGD("crc: indexed %zu PT_LOAD range(s) from %s", added, path);
    return 0;
}

// 安装阶段把目标模块在 maps / dl_iterate_phdr 里的所有映射打出来。
//
// 检测方（以及本模块的 README）都把“同一 libc 出现多条 offset==0 的映射”当成重复
// 加载的强信号；出现多余映射时日志能直接看出是谁、在哪一段，而不是只看到一句“CRC
// 不一致”。
struct MappingLogContext {
    const ImageTable *table;
    size_t *entries;
};

bool visit_module_mapping(const Syscall::MapsEntry &entry, void *context) {
    MappingLogContext *log = static_cast<MappingLogContext *>(context);
    if (entry.path[0] != '/') {
        return true;
    }
    // 只按 basename 比：同一文件的不同路径写法（/system 软链、/apex 真身、检查方自己
    // 拷贝出来的副本）都要打出来，否则“多一条映射”只知其然。
    std::string stripped = Syscall::strip_deleted_suffix(entry.path);
    const char *name = Syscall::basename_of(stripped.c_str());
    for (size_t i = 0; i < log->table->module_count; ++i) {
        if (strcmp(name, log->table->modules[i].name) != 0) {
            continue;
        }
        ++log->entries[i];
        LOGI("crc: maps %s [%#" PRIxPTR "-%#" PRIxPTR "] off=%#" PRIx64 " perm=%s path=%s",
             log->table->modules[i].name, entry.start, entry.end,
             static_cast<uint64_t>(entry.offset), entry.perm, entry.path);
        break;
    }
    return true;
}

struct PhdrProbe {
    const char *path;
    uintptr_t addr;
    bool found;
};

int probe_phdr(struct dl_phdr_info *info, size_t, void *data) {
    PhdrProbe *probe = static_cast<PhdrProbe *>(data);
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
    const TableRead view;
    const ImageTable &table = view.table();
    size_t modules = table.module_count;
    if (modules == 0) {
        return;
    }

    size_t entries[Crc::kMaxImageModules] = {};
    size_t ranges_per_module[Crc::kMaxImageModules] = {};
    for (size_t i = 0; i < table.range_count; ++i) {
        if (table.ranges[i].module < modules) {
            ++ranges_per_module[table.ranges[i].module];
        }
    }

    MappingLogContext log{&table, entries};
    Syscall::for_each_maps_entry(&visit_module_mapping, &log);

    for (size_t i = 0; i < modules; ++i) {
        PhdrProbe probe{};
        probe.path = table.modules[i].path;
        dl_iterate_phdr(probe_phdr, &probe);
        LOGI("crc: module %s: maps entries=%zu, indexed ranges=%zu, maps base=%#" PRIxPTR
             ", phdr base=%#" PRIxPTR "%s",
             table.modules[i].name, entries[i], ranges_per_module[i], table.modules[i].base,
             probe.addr, probe.found ? "" : " (not in dl_iterate_phdr)");
        if (entries[i] > 1) {
            LOGW("crc: %s has %zu maps entries; the detector may flag duplicate mappings",
                 table.modules[i].name, entries[i]);
        }
    }
}

// 从 fd 读满 [offset, offset+length)。EINTR 重试，短读继续补。
bool pread_full(int fd, uint64_t offset, void *buffer, size_t length) {
    uint8_t *cursor = static_cast<uint8_t *>(buffer);
    size_t done = 0;
    while (done < length) {
        long got = syscall(__NR_pread64, fd, cursor + done, length - done,
                           static_cast<off_t>(offset + done));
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

// 返回第一个 end > address 的区间下标。
size_t first_range_after(const ImageTable &table, uintptr_t address) {
    size_t lo = 0;
    size_t hi = table.range_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (table.ranges[mid].end <= address) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

bool range_before(const ImageRange &a, const ImageRange &b) {
    return a.begin < b.begin;
}

}  // namespace

size_t Crc::prepare_images() {
    // 允许重复调用：只有第一次会真正建立索引（preload_init 用 Hook::Once 保证，这里
    // 再加一道防御，避免清空已发布的热路径数据）。
    if (image_range_count() != 0) {
        return image_range_count();
    }

    std::lock_guard<std::mutex> lock(g_table_mutex);
    if (image_range_count() != 0) {
        return image_range_count();
    }

    ImageTable &draft = g_draft;
    memset(&draft, 0, sizeof(draft));
    ScanState state{&draft};
    dl_iterate_phdr(collect_module, &state);

    if (draft.range_count == 0) {
        return 0;
    }

    std::sort(draft.ranges, draft.ranges + draft.range_count, range_before);

    if (!publish_table(draft)) {
        // 所有缓冲区都被长期读者占着（某次 /proc/self/mem 大块读取正卡在 pread 里）。
        // 放弃本次发布比让读者读到半张表安全；索引保持原样。
        LOGW("crc: no free index buffer, publishing skipped");
        return image_range_count();
    }
    LOGI("crc: %zu PT_LOAD range(s) prepared from %zu module(s)", draft.range_count,
         draft.module_count);
    log_module_mappings();
    return draft.range_count;
}

size_t Crc::add_image_module(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return SIZE_MAX;
    }

    // 快路径：已经在表里就别再重复建索引（巡检线程每轮都会调到这里）。容器可能是上
    // 一轮建失败的（那时 SELinux/目录还没就绪），所以顺手再试一次：就绪时只是一次
    // 原子读，失败时才真的去建。
    size_t existing = find_image_module(path);
    if (existing != SIZE_MAX) {
        ensure_image_container(existing);
        return existing;
    }

    // 先取文件身份与 ELF 头，确认它确实是已加载的 ELF 对象，再进表发布的写临界区。
    // 读文件不持锁：open/fstat/read 都是裸 syscall，不碰 linker。
    int fd = raw_open_readonly(path);
    if (fd < 0) {
        return SIZE_MAX;
    }
    struct stat st {};
    if (!raw_fstat(fd, &st) || st.st_size <= 0 ||
        static_cast<uint64_t>(st.st_size) > kMaxImageBytes) {
        raw_close(fd);
        return SIZE_MAX;
    }
    if (find_image_module_by_identity(static_cast<uint64_t>(st.st_dev),
                                      static_cast<uint64_t>(st.st_ino)) != SIZE_MAX) {
        // 同一 inode 已经用别的路径登记过（软链/bind mount），不重复建。
        raw_close(fd);
        return SIZE_MAX;
    }

    // 读 ELF 头解析 PT_LOAD。不用 dl_iterate_phdr：追加的 so 可能刚被 dlopen，linker
    // 内部锁不在我们控制范围内，而这里只需要文件里的段表。
    ElfW(Ehdr) eh {};
    if (!pread_full(fd, 0, &eh, sizeof(eh)) || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
        eh.e_phentsize != sizeof(ElfW(Phdr)) || eh.e_phnum == 0 || eh.e_phnum > 128) {
        raw_close(fd);
        return SIZE_MAX;
    }
    if (static_cast<uint64_t>(eh.e_phoff) > static_cast<uint64_t>(st.st_size)) {
        raw_close(fd);
        return SIZE_MAX;
    }

    ElfW(Phdr) phdrs[128];
    size_t ph_size = static_cast<size_t>(eh.e_phnum) * sizeof(ElfW(Phdr));
    if (!pread_full(fd, static_cast<uint64_t>(eh.e_phoff), phdrs, ph_size)) {
        raw_close(fd);
        return SIZE_MAX;
    }
    raw_close(fd);

    uintptr_t base = module_load_bias(path);
    if (base == 0) {
        return SIZE_MAX;
    }

    size_t module_index = SIZE_MAX;
    {
        std::lock_guard<std::mutex> lock(g_table_mutex);

        // 取锁后复查：另一个线程可能刚刚加过同一个模块。
        size_t again = find_image_module(path);
        if (again != SIZE_MAX) {
            return again;
        }
        const ImageTable &current = active_table();
        if (current.module_count >= kMaxImageModules) {
            LOGW("crc: module table full, %s not mirrored", path);
            return SIZE_MAX;
        }

        ImageTable &draft = g_draft;
        draft = current;
        module_index = draft.module_count;
        size_t added = 0;
        for (size_t i = 0; i < static_cast<size_t>(eh.e_phnum); ++i) {
            const ElfW(Phdr) &ph = phdrs[i];
            if (ph.p_type != PT_LOAD || ph.p_memsz == 0 || ph.p_filesz == 0) {
                continue;
            }
            if (static_cast<uint64_t>(ph.p_offset) > static_cast<uint64_t>(st.st_size) ||
                static_cast<uint64_t>(ph.p_filesz) >
                    static_cast<uint64_t>(st.st_size) - static_cast<uint64_t>(ph.p_offset)) {
                continue;
            }
            if (draft.range_count >= kMaxImageRanges) {
                LOGW("crc: range table full, %s partially indexed", path);
                break;
            }
            ImageRange &range = draft.ranges[draft.range_count];
            range.begin = base + static_cast<uintptr_t>(ph.p_vaddr);
            range.end = range.begin + static_cast<uintptr_t>(ph.p_memsz);
            range.file_offset = static_cast<uintptr_t>(ph.p_offset);
            range.file_size = static_cast<size_t>(ph.p_filesz);
            range.module = module_index;
            range.writable = (ph.p_flags & PF_W) != 0;
            ++draft.range_count;
            ++added;
        }

        if (added == 0) {
            return SIZE_MAX;
        }

        ImageModule &module = draft.modules[module_index];
        snprintf(module.name, sizeof(module.name), "%s", path_basename(path));
        snprintf(module.path, sizeof(module.path), "%s", path);
        module.base = base;
        module.file_size = static_cast<size_t>(st.st_size);
        module.dev = static_cast<uint64_t>(st.st_dev);
        module.ino = static_cast<uint64_t>(st.st_ino);
        ++draft.module_count;

        // 区间表必须保持按 begin 升序：touches_image / sanitize_memory 全靠二分定位。
        // 新增区间数量很少（一个 so 通常 3~4 段），插入排序比整体 sort 省。
        ImageRange *begin = draft.ranges;
        ImageRange *end = draft.ranges + draft.range_count;
        for (ImageRange *it = begin + (draft.range_count - added); it != end; ++it) {
            ImageRange key = *it;
            ImageRange *pos = it;
            while (pos != begin && (pos - 1)->begin > key.begin) {
                *pos = *(pos - 1);
                --pos;
            }
            *pos = key;
        }

        if (!publish_table(draft)) {
            // 没抢到可写的缓冲区：放弃这次注册，不要留下“模块已进表但索引还是旧的”
            // 这种半状态。巡检线程下一轮会重试。
            LOGW("crc: no free index buffer, %s not mirrored this round", path);
            return SIZE_MAX;
        }
        LOGI("crc: mirroring %s (%zu PT_LOAD range(s), %zu module(s) total)", path, added,
             draft.module_count);
    }

    // 容器要赶在检测方来读之前建好。
    //
    // 这一步不只是“省一次惰性创建”：touches_image / sanitize_memory 都以
    // image_container_active() 决定要不要伪装内存读取。容器没就绪时内存侧仍在伪装，
    // 磁盘侧却还没建好镜像——检测方读一次内存、读一次磁盘，两边对不上。所以注册完
    // 立刻把容器落实，让两侧从第一刻起就讲同一个故事。
    //
    // 放在 g_table_mutex 之外：建容器要取 snapshot 的锁，还可能要拷几十 MB，塞进表
    // 发布的临界区会让所有等着追加模块的线程陪着等。
    if (!ensure_image_container(module_index)) {
        LOGD("crc: image container for %s not ready yet", path);
    }
    return module_index;
}

size_t Crc::image_generation() {
    return g_generation.load(std::memory_order_acquire);
}

size_t Crc::image_range_count() {
    const TableRead view;
    return view.table().range_count;
}

size_t Crc::image_module_count() {
    const TableRead view;
    return view.table().module_count;
}

const Crc::ImageModule *Crc::image_module_at(size_t index) {
    // 返回活动表里的地址：写者只覆盖非活动缓冲区，因此单次发布内内容稳定。但运行期
    // 追加模块会整体替换表，所以这个指针只在当前调用栈内可用——需要长期有效（交给
    // 内核）的路径用 copy_image_module_path()。
    const ImageTable &table = active_table();
    if (index >= table.module_count) {
        return nullptr;
    }
    return &table.modules[index];
}

bool Crc::copy_image_module_path(size_t index, char *out, size_t capacity) {
    if (out == nullptr || capacity == 0) {
        return false;
    }
    out[0] = '\0';
    // 持读者护栏：拷贝期间写者不会覆盖这张表，与 sanitize_memory 的热路径用同一个
    // 护栏，不额外加锁。
    const TableRead view;
    const ImageTable &table = view.table();
    if (index >= table.module_count) {
        return false;
    }
    size_t length = strnlen(table.modules[index].path, sizeof(table.modules[index].path));
    if (length == 0 || length >= capacity) {
        return false;
    }
    memcpy(out, table.modules[index].path, length);
    out[length] = '\0';
    return true;
}

bool Crc::copy_image_module(size_t index, ImageModule *out) {
    if (out == nullptr) {
        return false;
    }
    const TableRead view;
    const ImageTable &table = view.table();
    if (index >= table.module_count) {
        return false;
    }
    *out = table.modules[index];
    return true;
}

bool Crc::image_module_size_matches(uint64_t size, uint64_t slack) {
    const TableRead view;
    const ImageTable &table = view.table();
    for (size_t i = 0; i < table.module_count; ++i) {
        if (size == static_cast<uint64_t>(table.modules[i].file_size) + slack) {
            return true;
        }
    }
    return false;
}

bool Crc::image_module_name_matches(const char *basename) {
    if (basename == nullptr || basename[0] == '\0') {
        return false;
    }
    char first = basename[0];
    const TableRead view;
    const ImageTable &table = view.table();
    for (size_t i = 0; i < table.module_count; ++i) {
        if (table.modules[i].name[0] == first && strcmp(table.modules[i].name, basename) == 0) {
            return true;
        }
    }
    return false;
}

const Crc::ImageRange *Crc::image_ranges(size_t *count) {
    const ImageTable &table = active_table();
    if (count != nullptr) {
        *count = table.range_count;
    }
    return table.range_count != 0 ? table.ranges : nullptr;
}

size_t Crc::copy_image_ranges(ImageRange *out, size_t capacity) {
    const TableRead view;
    const ImageTable &table = view.table();
    size_t count = table.range_count;
    if (out == nullptr || capacity == 0) {
        return count;
    }
    size_t copied = count < capacity ? count : capacity;
    if (copied != 0) {
        memcpy(out, table.ranges, copied * sizeof(ImageRange));
    }
    return copied;
}

size_t Crc::find_image_module(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return SIZE_MAX;
    }
    const TableRead view;
    const ImageTable &table = view.table();
    for (size_t i = 0; i < table.module_count; ++i) {
        if (path_equals_module(path, table.modules[i].path)) {
            return i;
        }
    }
    return SIZE_MAX;
}

size_t Crc::find_image_module_by_identity(uint64_t dev, uint64_t ino) {
    if (dev == 0 || ino == 0) {
        return SIZE_MAX;
    }
    const TableRead view;
    const ImageTable &table = view.table();
    for (size_t i = 0; i < table.module_count; ++i) {
        if (table.modules[i].dev == dev && table.modules[i].ino == ino) {
            return i;
        }
    }
    return SIZE_MAX;
}

Crc::ImageReader::~ImageReader() {
    close();
}

bool Crc::ImageReader::open(size_t module_index) {
    close();
    const TableRead view;
    const ImageTable &table = view.table();
    if (module_index >= table.module_count) {
        return false;
    }
    fd_ = raw_open_readonly(table.modules[module_index].path);
    return fd_ >= 0;
}

bool Crc::ImageReader::read(uint64_t offset, void *buffer, size_t length) {
    if (buffer == nullptr || length == 0) {
        return true;
    }
    if (fd_ < 0) {
        return false;
    }
    return pread_full(fd_, offset, buffer, length);
}

void Crc::ImageReader::close() {
    if (fd_ >= 0) {
        raw_close(fd_);
        fd_ = -1;
    }
}

bool Crc::ImageReader::is_open() const {
    return fd_ >= 0;
}

int Crc::ImageReader::native_fd() const {
    return fd_;
}

bool Crc::read_image_bytes(size_t module_index, uint64_t offset, void *buffer, size_t length) {
    if (buffer == nullptr || length == 0) {
        return true;
    }
    char path[PATH_MAX];
    {
        const TableRead view;
        const ImageTable &table = view.table();
        if (module_index >= table.module_count) {
            return false;
        }
        snprintf(path, sizeof(path), "%s", table.modules[module_index].path);
    }

    // 按需打开：不保留常开 fd。调用点都在非信号上下文，一次 open/close 的开销远小于
    // 被完整性检测抓到“常开的 libc fd”。
    int fd = raw_open_readonly(path);
    if (fd < 0) {
        return false;
    }
    bool ok = pread_full(fd, offset, buffer, length);
    raw_close(fd);
    return ok;
}

bool Crc::touches_image(uintptr_t address, size_t length) {
    if (length == 0) {
        return false;
    }
    const TableRead view;
    const ImageTable &table = view.table();
    size_t count = table.range_count;
    if (count == 0) {
        return false;
    }
    uintptr_t end = address + length;
    if (end < address) {
        return false;
    }
    for (size_t i = first_range_after(table, address); i < count; ++i) {
        if (table.ranges[i].begin >= end) {
            break;
        }
        if (address < table.ranges[i].end && !table.ranges[i].writable &&
            !image_container_active(table.ranges[i].module)) {
            // 与 sanitize_memory 用同一个判据：容器就绪的模块本来就不会被改写，这里
            // 不要报 true，否则 crc_memread 会为它白白发一次 readlinkat 去确认“这个
            // fd 是不是 /proc/<pid>/mem”。
            return true;
        }
    }
    return false;
}

void Crc::sanitize_memory(uintptr_t address, void *buffer, size_t length) {
    if (buffer == nullptr || length == 0) {
        return;
    }
    const TableRead view;
    const ImageTable &table = view.table();
    size_t count = table.range_count;
    if (count == 0) {
        return;
    }
    uintptr_t end = address + length;
    if (end < address) {
        return;
    }

    size_t lo = first_range_after(table, address);

    // 一次读取常常横跨同一个模块的好几个 PT_LOAD 区间；不要每段都 open/pread/close
    // 一遍。
    ImageReader reader;
    size_t reader_module = SIZE_MAX;

    uint8_t *dst = static_cast<uint8_t *>(buffer);
    for (size_t i = lo; i < count; ++i) {
        const ImageRange &range = table.ranges[i];
        if (range.begin >= end) {
            break;
        }
        if (range.writable) {
            // 可写段（GOT/.data）运行期内容与磁盘不同，替换会破坏语义。
            continue;
        }
        if (image_container_active(range.module)) {
            // 这个模块已经有磁盘镜像容器，磁盘侧读到的是“活内存”的字节。
            //
            // 此时内存侧必须保持原样，不能再换成磁盘字节——两个方向必须讲同一个
            // 故事：检测方直接解引用自己地址空间里的 region.start 看到的是活内存 P；
            // 它再 open 磁盘上的 libc.so 算一次 CRC，拿到的是镜像里的 P。两次一致，
            // “可执行段被改写”不成立。
            //
            // 反过来，若这里继续把 /proc/self/mem 的读取换成磁盘字节 D，检测方只要
            // 分别走这两条通道各读一次就会得到 D ≠ P —— 那等于亲手把“内存与磁盘不
            // 一致”这个结论送给它，比不做任何伪装还糟。
            //
            // 只有镜像容器建不出来的模块（memfd 与临时文件都失败）才退回旧策略：磁盘
            // 侧无法伪装，只好尽量让内存侧看起来像磁盘。
            continue;
        }
        uintptr_t start = std::max(address, range.begin);
        uintptr_t stop = std::min(end, range.end);
        if (start >= stop) {
            continue;
        }
        uintptr_t delta = start - range.begin;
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
            // 读失败时保留调用方刚读到的原始字节，绝不清零。清零是自证：真实进程里
            // 这段内存不可能整片是 0，检测方一看到成片的 0 就知道有人在改返回值。
            // 保留原字节最坏情况只是“这次没伪装成功”，而不是“主动暴露”。
            if (reader_module != range.module) {
                // 只有 open 成功才记住这个模块，否则下一段还要再试一次（镜像文件可能
                // 刚被 rename 换过，重试有机会成功）。
                if (reader.open(range.module)) {
                    reader_module = range.module;
                }
            }
            if (reader_module == range.module) {
                // 磁盘字节按需 pread：本模块在 maps 里不留任何模块路径映射。
                reader.read(static_cast<uint64_t>(range.file_offset) + delta, out, copy);
            }
        }
        if (copy < static_cast<size_t>(stop - start)) {
            // p_memsz 比 p_filesz 大的部分（.bss 尾部）在磁盘上是零。
            memset(out + copy, 0, static_cast<size_t>(stop - start) - copy);
        }
    }
}

}  // namespace box
