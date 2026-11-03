#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_snapshot.h"

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "crc_image.h"
#include "log.h"
#include "syscall/syscall_scan.h"

// 老内核（Android 6 / 3.10）没有 memfd_create，需要退回临时文件。
#ifndef __NR_memfd_create
#define __NR_memfd_create 279
#endif
// copy_file_range 是 4.5 才有的；没有时退回用户态搬运。
#ifndef __NR_copy_file_range
#define __NR_copy_file_range 285
#endif

namespace box::crc {
namespace {

constexpr size_t kMaxSlots = kMaxImageModules;
constexpr size_t kMaxAppDirs = 6;

// 同一个模块的镜像最多这么频繁地重建一次。
//
// 重建要整份重写文件（libart 有几十 MB）：检测方在循环里连续 open 同一个模块
// 几十次时，每次都重建就是几十次全量拷贝，命中路径直接卡死在 pwrite 上。而真正
// 需要“重建”的理由只有一个——之后又装上了新的 hook 补丁，那是毫秒级偶然事件，
// 不是每次 open 都会发生。250ms 的窗口既能把“启动后再装的 hook”带进去，也能把
// 连发命中合并成一次重建。
constexpr int64_t kMinRefreshIntervalNs = 250 * 1000 * 1000;


int64_t monotonic_ns() {
    struct timespec ts {};
    if (syscall(__NR_clock_gettime, CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

// 镜像容器比模块文件本身多留一点尾部（不写内容，sparse 零页）。
//
// 检测方枚举 /proc/self/fd 和应用目录时，常用“大小正好等于 libc”作为判据；
// 多出来的 slack 让 st_size 与真实模块文件不一致，同时不影响按文件偏移读取
// 任何 PT_LOAD 区间（读到的仍是同样的字节）。
//
// 常量本身在头文件里（kImageSlackBytes）：fd 视图过滤器要用它做“这个 fd 的大小
// 是不是镜像容器”的初筛，两边一旦不同步，初筛会永远不命中。
off_t image_container_size(const ImageModule *module) {
    return static_cast<off_t>(module->file_size) + static_cast<off_t>(kImageSlackBytes);
}

// memfd 与磁盘镜像用同一套命名，便于 module_index_for_image_path 反查。
void image_file_name(char *buffer, size_t size, size_t index, const char *suffix) {
    // pid 只用来让不同进程的镜像名字互不相同；syscall(__NR_getpid) 每次拼名字都发
    // 一次系统调用，缓存下来。
    static const int pid = static_cast<int>(syscall(__NR_getpid));
    snprintf(buffer, size, ".art_cache_%d_%zu.%s", pid, index, suffix);
}

struct SnapshotSlot {
    // ready / filled 用原子量：命中路径（statx/fstat 反查 fd 身份）不取全局锁，
    // 只读这两个标志。path 在 ready 发布之前写好，之后不再改写。
    std::atomic<bool> ready{false};
    std::atomic<bool> filled{false};  // 至少成功填过一次内容；没填过的空文件不能交出去
    // 上次成功重建的 CLOCK_MONOTONIC 时间戳（纳秒，0 表示还没建过）。命中路径在
    // 锁外读它做节流判断，见 kMinRefreshIntervalNs。
    std::atomic<int64_t> last_refresh_ns{0};
    bool memfd = true;
    bool warned = false;
    int stable_fd = -1;
    // 稳定路径：memfd 模式是 "/proc/self/fd/<stable_fd>"，临时文件模式是固定的
    // 文件名。两种情况下的字符串都不会再被改写，可以安全地交给其它线程使用。
    char path[PATH_MAX] = {};
    char temp_path[PATH_MAX] = {};
};

SnapshotSlot g_slots[kMaxSlots];
std::mutex g_slot_mutex;

// 距上次成功重建是否还不满节流窗口（见 kMinRefreshIntervalNs）。
// 快路径与“取锁后复查”共用这一份判断，两边行为不会漂移。
bool refresh_not_due(const SnapshotSlot &slot) {
    const int64_t last = slot.last_refresh_ns.load(std::memory_order_acquire);
    return last != 0 && monotonic_ns() - last < kMinRefreshIntervalNs;
}

char g_tmp_dir[PATH_MAX] = {};
size_t g_ready_count = 0;

// 一个 PT_LOAD 区间的写入计划：把活内存 [source, source+length) 写到镜像文件的
// offset 处。range 表在 prepare_images() 之后只读，所以计划可以建一次反复用。
struct WritePlan {
    uint64_t offset = 0;
    uintptr_t source = 0;
    size_t length = 0;
};

// 分段写：单次 pwrite64 可能只写一部分（memfd 一般不会，但临时文件在极端情况下会）。
bool write_all_at(int fd, const void *data, size_t length, uint64_t offset) {
    const auto *bytes = static_cast<const uint8_t *>(data);
    while (length != 0) {
        const long written = syscall(__NR_pwrite64, fd, bytes, length, static_cast<off_t>(offset));
        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (written == 0) {
            return false;
        }
        const size_t step = static_cast<size_t>(written);
        bytes += step;
        length -= step;
        offset += step;
    }
    return true;
}

// 内核内直接搬运 src_fd -> dst_fd。
//
// memfd 到 memfd（或 tmpfs 到 tmpfs）时 copy_file_range 完全落在内核里，不做任何
// 用户态拷贝；几十 MB 的 libart.so 从“每次刷新搬一遍内存”变成一次 splice 语义的
// 复制。老内核（< 4.5）没有这个 syscall，返回 false 由调用方退回用户态搬运。
bool copy_range_all(int dst_fd, int src_fd, uint64_t length) {
    uint64_t done = 0;
    while (done < length) {
        const long copied =
            syscall(__NR_copy_file_range, src_fd, nullptr, dst_fd, nullptr,
                    static_cast<size_t>(length - done), 0u);
        if (copied > 0) {
            done += static_cast<uint64_t>(copied);
            continue;
        }
        if (copied == 0) {
            // 源文件比期望短：内容不完整，退回用户态搬运再试一次。
            return false;
        }
        if (errno == EINTR) {
            continue;
        }
        // EINVAL/ENOSYS/EXDEV/EBADF：这个内核对 memfd/tmpfs 组合不支持，交给调用方。
        return false;
    }
    return true;
}

// 生成一个模块的镜像内容：磁盘文件原样，再让所有 PT_LOAD 区间被当前内存覆盖。
//
// 内存里的 hook 补丁（Dobby 在函数入口写的跳转）都落在可执行段，所以这些区间
// 会被“活内存”覆盖；.got/.data 这类可写段也必须覆盖成活内存——检测方从镜像
// 文件里读 GOT 时，看到的是已经重定位过的指针，而不是磁盘上的旧值。
bool fill_image_locked(size_t module_index, int fd) {
    // 拷一份再干活：整个填充流程要连续用 file_size 好几轮（ftruncate、分块拷贝、
    // 尾部裁剪），中途若插进一次 add_image_module 的发布，模块表就换了内容。
    ImageModule module_copy {};
    if (fd < 0 || !copy_image_module(module_index, &module_copy)) {
        return false;
    }
    const ImageModule *module = &module_copy;
    if (syscall(__NR_ftruncate, fd, image_container_size(module)) != 0) {
        return false;
    }

    // 整份打开一次源文件，后续分块读取都复用它。
    ImageReader reader;
    if (!reader.open(module_index)) {
        return false;
    }

    // 1) 磁盘内容：优先交给内核（copy_file_range），失败再退回 pread + pwrite。
    bool copied_in_kernel = false;
    if (module->file_size != 0) {
        copied_in_kernel = copy_range_all(fd, reader.native_fd(), module->file_size);
    }

    if (!copied_in_kernel) {
        // copy_file_range 可能已经搬了一部分才失败；下面的循环一律用显式偏移
        // （pread/pwrite）从头覆盖一遍，不依赖两个 fd 的当前位置。
        uint8_t chunk[16384];
        size_t copied = 0;
        while (copied < module->file_size) {
            size_t step = module->file_size - copied;
            if (step > sizeof(chunk)) {
                step = sizeof(chunk);
            }
            if (!reader.read(static_cast<uint64_t>(copied), chunk, step)) {
                return false;
            }
            if (!write_all_at(fd, chunk, step, static_cast<uint64_t>(copied))) {
                return false;
            }
            copied += step;
        }
    }

    // 区间表在运行期会被追加（crc_svcbridge 每插桩一个应用 so 就注册一个），
    // 追加后整张表换新。这里先拷一份再用：整个填充流程要按区间表逐段 pwrite，
    // 而 add_image_module 那边持的是 g_table_mutex，与本流程的 g_slot_mutex 互不
    // 相干——直接用活动表内部指针，中途被发布打断就会读到新旧混合的内容。
    //
    // 版本号必须在**拷贝之前**取：若拷贝之后又发生一次发布，缓存的 generation
    // 就落后于表，下一次调用会重建计划，而不是拿旧计划配新表。
    const size_t generation = image_generation();

    // 2) PT_LOAD 活内存覆盖。镜像文件的写入完全由 range 表决定，所以“每个模块
    //    要写哪几段、写到哪个偏移”可以算一次就缓存下来，之后每次刷新只按计划
    //    pwrite。
    //
    //    缓存必须跟着 image_generation() 走，否则新模块的段永远进不了写入计划，
    //    镜像里就没有它的活内存字节。
    //
    //    用一张按模块切片的扁平表：一次把所有模块的计划都建好（总量不超过
    //    kMaxImageRanges），这样 libc / libart 交替刷新时也不必反复重建。
    // 这几个 static 只在 g_slot_mutex 下写（fill_image_locked 的调用者都持锁），
    // 所以不需要再加原子量。
    static WritePlan s_plans[kMaxImageRanges];
    static size_t s_plan_begin[kMaxImageModules];
    static size_t s_plan_end[kMaxImageModules];
    static bool s_plan_built = false;
    static size_t s_plan_generation = SIZE_MAX;

    if (!s_plan_built || s_plan_generation != generation) {
        // 只有要重建计划时才拷区间表：稳态下的每次刷新只按已有计划走，不必为
        // 30KB 的表白搬一遍内存。
        static ImageRange s_range_copy[kMaxImageRanges];
        const size_t range_count = copy_image_ranges(s_range_copy, kMaxImageRanges);
        const ImageRange *ranges = s_range_copy;
        size_t cursor = 0;
        const size_t module_total = image_module_count();
        for (size_t index = 0; index < module_total && index < kMaxImageModules; ++index) {
            s_plan_begin[index] = cursor;
            for (size_t i = 0; i < range_count && cursor < kMaxImageRanges; ++i) {
                const ImageRange &range = ranges[i];
                if (range.module != index) {
                    continue;
                }
                size_t length = static_cast<size_t>(range.end - range.begin);
                if (length > range.file_size) {
                    // p_memsz 超出 p_filesz 的尾部（.bss）在文件里不存在，跳过。
                    length = range.file_size;
                }
                if (length == 0) {
                    continue;
                }
                s_plans[cursor].offset = static_cast<uint64_t>(range.file_offset);
                s_plans[cursor].source = range.begin;
                s_plans[cursor].length = length;
                ++cursor;
            }
            s_plan_end[index] = cursor;
        }
        // 表变短时（理论上不会，但要防）把余下的模块计划清成空区间。
        for (size_t index = module_total; index < kMaxImageModules; ++index) {
            s_plan_begin[index] = cursor;
            s_plan_end[index] = cursor;
        }
        s_plan_built = true;
        s_plan_generation = generation;
    }

    const size_t plan_begin = module_index < kMaxImageModules ? s_plan_begin[module_index] : 0;
    const size_t plan_end = module_index < kMaxImageModules ? s_plan_end[module_index] : 0;
    for (size_t i = plan_begin; i < plan_end; ++i) {
        const WritePlan &plan = s_plans[i];
        if (!write_all_at(fd, reinterpret_cast<const void *>(plan.source), plan.length,
                          plan.offset)) {
            return false;
        }
    }

    // 抽查：镜像里每个区间的前 16 字节是否等于当前内存。前几次刷新才打，用来
    // 区分“镜像没生成对”和“检测方读到的根本不是镜像”这两种情况。
    static std::atomic<int> verify_logs{0};
    if (verify_logs.fetch_add(1, std::memory_order_relaxed) < 3) {
        // 这里重新拿一份区间表：上面那份只活在重建计划的分支里（稳态刷新不拓
        // 拷贝），而抽查本身是前几次才做的稀罕事，多拷一次 30KB 无所谓。
        static ImageRange s_verify_ranges[kMaxImageRanges];
        const size_t verify_count = copy_image_ranges(s_verify_ranges, kMaxImageRanges);
        size_t verified = 0;
        size_t mismatched = 0;
        for (size_t i = 0; i < verify_count; ++i) {
            const ImageRange &range = s_verify_ranges[i];
            if (range.module != module_index || range.file_size < 16) {
                continue;
            }
            uint8_t in_file[16] = {};
            if (syscall(__NR_pread64, fd, in_file, sizeof(in_file),
                        static_cast<off_t>(range.file_offset)) !=
                static_cast<long>(sizeof(in_file))) {
                continue;
            }
            ++verified;
            if (memcmp(in_file, reinterpret_cast<const void *>(range.begin),
                       sizeof(in_file)) != 0) {
                ++mismatched;
                LOGW("crc: image mismatch for %s at file offset %lx", module->name, range.file_offset);
            }
        }
        LOGI("crc: image verify for %s: %zu range(s) sampled, %zu mismatched",
             module->name, verified, mismatched);
    }
    return true;
}

int create_memfd(const char *name) {
    // 不设 MFD_CLOEXEC：检测方要能通过 /proc/self/fd/<n> 长时间反复打开它。
    return static_cast<int>(syscall(__NR_memfd_create, name, 0u));
}

// 用裸 openat 验证这个路径真的能被本进程以只读方式打开。
//
// 关键：SELinux 对 memfd 的标签是 appdomain_tmpfs，untrusted_app 通常**不允许**
// 按路径 open 它（实测直接 EACCES，并伴随 avc denied），所以 memfd 创建成功不代表
// 检测方（或任何按路径打开的代码）能读到它。必须在选路时真的试开一次。
bool path_is_openable(const char *path) {
    const int fd = static_cast<int>(
        syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC, 0));
    if (fd < 0) {
        return false;
    }
    syscall(__NR_close, fd);
    return true;
}

// 只建立容器（固定 fd + 路径 + 文件大小），内容留到第一次真正重定向时再填：
// libart.so 这类模块可能有几十 MB，进程启动时就整份复制一遍太浪费。
bool create_memfd_slot_locked(size_t index) {
    SnapshotSlot &slot = g_slots[index];
    ImageModule module_copy {};
    if (!copy_image_module(index, &module_copy)) {
        return false;
    }
    char name[64];
    image_file_name(name, sizeof(name), index, "bin");
    const int fd = create_memfd(name);
    if (fd < 0) {
        return false;
    }
    if (syscall(__NR_ftruncate, fd, image_container_size(&module_copy)) != 0) {
        syscall(__NR_close, fd);
        return false;
    }
    slot.memfd = true;
    slot.stable_fd = fd;
    snprintf(slot.path, sizeof(slot.path), "/proc/self/fd/%d", fd);
    if (!path_is_openable(slot.path)) {
        syscall(__NR_close, fd);
        slot.stable_fd = -1;
        slot.memfd = false;
        slot.path[0] = '\0';
        return false;
    }
    return true;
}

bool refresh_memfd_locked(size_t index) {
    SnapshotSlot &slot = g_slots[index];
    char name[64];
    image_file_name(name, sizeof(name), index, "bin");
    const int temp = create_memfd(name);
    if (temp < 0) {
        return false;
    }
    if (!fill_image_locked(index, temp)) {
        syscall(__NR_close, temp);
        return false;
    }
    // 用 dup3 原子替换：stable_fd 这个 fd 号始终有效，路径 "/proc/self/fd/<n>"
    // 不变；已经打开的读者继续读旧文件（完整内容），之后打开的读者读新内容。
    if (syscall(__NR_dup3, temp, slot.stable_fd, 0) != 0) {
        syscall(__NR_close, temp);
        return false;
    }
    syscall(__NR_close, temp);
    return true;
}

bool refresh_file_locked(size_t index) {
    SnapshotSlot &slot = g_slots[index];
    const int fd = static_cast<int>(syscall(__NR_openat, AT_FDCWD, slot.temp_path,
                                            O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    if (fd < 0) {
        return false;
    }
    const bool filled = fill_image_locked(index, fd);
    syscall(__NR_close, fd);
    if (!filled) {
        syscall(__NR_unlinkat, AT_FDCWD, slot.temp_path, 0);
        return false;
    }
    // rename 是原子的：读者在这一刻打开固定路径，要么看到旧文件、要么看到新文件，
    // 不会读到写了一半的内容。
    if (syscall(__NR_renameat, AT_FDCWD, slot.temp_path, AT_FDCWD, slot.path) != 0) {
        syscall(__NR_unlinkat, AT_FDCWD, slot.temp_path, 0);
        return false;
    }
    return true;
}

// 老内核没有 memfd_create 时的退路：写在临时文件里，再 rename 到固定文件名。
// 目录“存在”不代表“可写”（scoped storage 下的 /sdcard 就是如此），所以可用性
// 只能在真正写一次之后才知道；成功后把目录记下来给后续模块复用。
const char *const kTmpDirCandidates[] = {getenv("TMPDIR"), getenv("TMP"), getenv("TEMP"),
                                         getenv("HOME"), getenv("EXTERNAL_STORAGE"),
                                         "/data/local/tmp", "/sdcard", "/storage/emulated/0"};

bool is_directory(const char *dir) {
    struct stat st {};
    return syscall(__NR_newfstatat, AT_FDCWD, dir, &st, 0) == 0 && S_ISDIR(st.st_mode);
}

bool try_file_slot_locked(size_t index, const char *dir) {
    SnapshotSlot &slot = g_slots[index];
    ImageModule module_copy {};
    if (!copy_image_module(index, &module_copy)) {
        return false;
    }
    // 镜像放在 cache/ 下的一个子目录里：完整性检测常见做法是 getdents64 只扫
    // 一层目录，遇到子目录（不是 regular file）就跳过；同时文件名刻意不含任何
    // 与“crc / 镜像”相关的字样。
    //
    // 子目录名与文件名还要在枚举结果里被隐藏（crc_viewhook 的 DirentHideFilter），
    // 否则上面这条假设就只是“检测方大概不会递归”——那不是防护，是运气。
    char subdir[PATH_MAX];
    snprintf(subdir, sizeof(subdir), "%s/.artwork", dir);
    if (syscall(__NR_mkdirat, AT_FDCWD, subdir, 0700) != 0 && errno != EEXIST) {
        slot.path[0] = '\0';
        slot.temp_path[0] = '\0';
        return false;
    }

    char name[64];
    image_file_name(name, sizeof(name), index, "bin");
    snprintf(slot.path, sizeof(slot.path), "%s/%s", subdir, name);
    image_file_name(name, sizeof(name), index, "tmp");
    snprintf(slot.temp_path, sizeof(slot.temp_path), "%s/%s", subdir, name);

    // 建空文件并设好大小，同时也验证了这个目录确实可写（目录存在不代表可写）。
    const int fd = static_cast<int>(syscall(__NR_openat, AT_FDCWD, slot.path,
                                            O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    if (fd < 0) {
        slot.path[0] = '\0';
        slot.temp_path[0] = '\0';
        return false;
    }
    const bool sized = syscall(__NR_ftruncate, fd, image_container_size(&module_copy)) == 0;
    syscall(__NR_close, fd);
    if (!sized) {
        syscall(__NR_unlinkat, AT_FDCWD, slot.path, 0);
        slot.path[0] = '\0';
        slot.temp_path[0] = '\0';
        return false;
    }
    slot.memfd = false;
    return true;
}

// 从 /proc/self/maps 里推出应用自己的私有目录。
//
// preload 的 constructor 比 ActivityThread 设置 TMPDIR 还早，这时环境变量往往
// 还是空的；但 maps 里一定有本进程加载过的库（例如 guest apk 的 so），从
// "/data/data/<pkg>/..." 或 "/data/user/0/<pkg>/..." 里就能取到 <pkg>，
// 再用它的 cache/ 目录——那是本进程自己可写、SELinux 也允许打开的位置。
void collect_app_dirs(char dirs[][PATH_MAX], size_t max, size_t *count) {
    size_t used = *count;
    box::syscall_hook::for_each_maps_entry(
        [&](const box::syscall_hook::MapsEntry &entry) {
            if (used >= max) {
                return false;
            }
            const char *prefix = nullptr;
            if (strncmp(entry.path, "/data/data/", 11) == 0) {
                prefix = "/data/data/";
            } else if (strncmp(entry.path, "/data/user/0/", 13) == 0) {
                prefix = "/data/user/0/";
            } else {
                return true;
            }
            const char *rest = entry.path + strlen(prefix);
            const char *slash = strchr(rest, '/');
            if (slash == nullptr || slash == rest) {
                return true;
            }
            const size_t package_length = static_cast<size_t>(slash - rest);
            if (package_length + 1 >= PATH_MAX) {
                return true;
            }
            char package[PATH_MAX];
            memcpy(package, rest, package_length);
            package[package_length] = '\0';

            const char *const suffixes[] = {"/cache", "/files", "/code_cache"};
            for (const char *suffix : suffixes) {
                if (used >= max) {
                    break;
                }
                char candidate[PATH_MAX];
                snprintf(candidate, sizeof(candidate), "%s%s%s", prefix, package, suffix);
                bool duplicate = false;
                for (size_t i = 0; i < used; ++i) {
                    if (strcmp(dirs[i], candidate) == 0) {
                        duplicate = true;
                        break;
                    }
                }
                if (!duplicate) {
                    snprintf(dirs[used], PATH_MAX, "%s", candidate);
                    ++used;
                }
            }
            return used < max;
        });
    *count = used;
}

bool init_file_slot_locked(size_t index) {
    if (g_tmp_dir[0] != '\0' && try_file_slot_locked(index, g_tmp_dir)) {
        return true;
    }
    g_tmp_dir[0] = '\0';
    for (const char *dir : kTmpDirCandidates) {
        if (dir == nullptr || dir[0] != '/' || !is_directory(dir)) {
            continue;
        }
        if (try_file_slot_locked(index, dir)) {
            snprintf(g_tmp_dir, sizeof(g_tmp_dir), "%s", dir);
            return true;
        }
    }

    char app_dirs[kMaxAppDirs][PATH_MAX] = {};
    size_t app_dir_count = 0;
    collect_app_dirs(app_dirs, kMaxAppDirs, &app_dir_count);
    for (size_t i = 0; i < app_dir_count; ++i) {
        if (!is_directory(app_dirs[i])) {
            continue;
        }
        if (try_file_slot_locked(index, app_dirs[i])) {
            snprintf(g_tmp_dir, sizeof(g_tmp_dir), "%s", app_dirs[i]);
            return true;
        }
    }
    return false;
}

bool init_slot_locked(size_t index) {
    SnapshotSlot &slot = g_slots[index];
    if (slot.ready.load(std::memory_order_acquire)) {
        return true;
    }

    // 1) 首选应用私有目录下的真实文件：SELinux 下 untrusted_app 往往不允许按
    //    路径打开 memfd（appdomain_tmpfs），而自己的数据目录里的普通文件可以。
    if (init_file_slot_locked(index)) {
        if (path_is_openable(slot.path)) {
            slot.ready.store(true, std::memory_order_release);
            ++g_ready_count;
            LOGI("crc: image container for module %zu ready at %s (temp file)", index,
                 slot.path);
            return true;
        }
        LOGW("crc: temp file %s cannot be opened, falling back to memfd", slot.path);
        syscall(__NR_unlinkat, AT_FDCWD, slot.path, 0);
        slot.path[0] = '\0';
        slot.temp_path[0] = '\0';
        g_tmp_dir[0] = '\0';
    }

    // 2) 退路 memfd：文件系统不可写时用，但必须确认 /proc/self/fd/<n> 真的能打开。
    if (create_memfd_slot_locked(index)) {
        slot.ready.store(true, std::memory_order_release);
        ++g_ready_count;
        LOGI("crc: image container for module %zu ready at %s (memfd)", index, slot.path);
        return true;
    }

    LOGW("crc: no usable image container for module %zu (neither a writable app dir "
         "nor an openable memfd)", index);
    return false;
}

}  // namespace

const char *refresh_image_file(size_t module_index) {
    if (module_index >= image_module_count()) {
        return nullptr;
    }
    SnapshotSlot &slot = g_slots[module_index];

    // 锁外快路径：容器已就绪、内容也填过，且距上次重建还不到节流窗口，直接返回
    // 上一次的路径。检测方连续 open 同一模块时不会反复触发全量重建，也不会去抢
    // 全局锁（重建 libart 那种几十 MB 的模块会持锁几百毫秒，其它 crc 命中全卡住）。
    if (slot.ready.load(std::memory_order_acquire) &&
        slot.filled.load(std::memory_order_acquire) && refresh_not_due(slot)) {
        return slot.path;
    }

    std::lock_guard<std::mutex> lock(g_slot_mutex);
    if (!slot.ready.load(std::memory_order_acquire) && !init_slot_locked(module_index)) {
        return nullptr;
    }
    // 拿到锁之后再看一次：别的线程可能刚刚重建过（快路径判断与取锁之间）。
    if (slot.filled.load(std::memory_order_acquire) && refresh_not_due(slot)) {
        return slot.path;
    }
    // 容器刚建好时里面还是空的（或全是零），所以这里必须真的填一次内容再交给
    // 调用方；之后每次命中都重建，把最新安装的 hook 补丁一起带进去。
    const bool refreshed = slot.memfd ? refresh_memfd_locked(module_index)
                                      : refresh_file_locked(module_index);
    if (!refreshed) {
        const int error = errno;
        if (!slot.warned) {
            slot.warned = true;
            LOGW("crc: refresh image for module %zu failed: %s (keeping previous content)",
                 module_index, strerror(error));
        }
        if (!slot.filled.load(std::memory_order_acquire)) {
            // 还没成功填过：把空文件/半成品交出去只会让检测方读到全零，不如不重定向。
            return nullptr;
        }
        return slot.path;
    }
    slot.filled.store(true, std::memory_order_release);
    slot.last_refresh_ns.store(monotonic_ns(), std::memory_order_release);
    return slot.path;
}

size_t module_index_for_image_path(const char *path) {
    if (path == nullptr) {
        return SIZE_MAX;
    }
    // 三种来源都认：
    //   磁盘镜像  <cache>/.artwork/.art_cache_<pid>_<index>.bin
    //   memfd     /proc/self/fd/N  readlink 得 /memfd:.art_cache_<pid>_<index>.bin (deleted)
    //   以及任何把该 basename 拼在末尾的路径。
    //
    // 这条路径在 fstat/statx 的 raw svc 观察者里逐次执行（检测方每查一次 fd 身份
    // 就走一遍），所以不用 sscanf（拉进完整的格式化解析）也不取互斥锁：手工解析
    // 数字，槽位只做原子读——ready 在 path 写好之后发布，发布后不再改写。
    const char *marker = path;
    for (;;) {
        marker = strstr(marker, ".art_cache_");
        if (marker == nullptr) {
            return SIZE_MAX;
        }
        const char *digits = marker + sizeof(".art_cache_") - 1;
        if (*digits >= '0' && *digits <= '9') {
            const char *cursor = digits;
            while (*cursor >= '0' && *cursor <= '9') {
                ++cursor;
            }
            if (*cursor == '_' && cursor[1] >= '0' && cursor[1] <= '9') {
                break;
            }
        }
        marker += sizeof(".art_cache_") - 1;
    }

    const char *p = marker + sizeof(".art_cache_") - 1;
    while (*p >= '0' && *p <= '9') {
        ++p;  // 跳过 pid
    }
    ++p;  // '_'
    size_t index = 0;
    while (*p >= '0' && *p <= '9') {
        const size_t digit = static_cast<size_t>(*p - '0');
        // 超长数字一律判未知，避免溢出后再拿去索引槽位表。
        if (index > (SIZE_MAX - digit) / 10) {
            return SIZE_MAX;
        }
        index = index * 10 + digit;
        ++p;
    }
    // 磁盘镜像是 "<dir>/.art_cache_<pid>_<idx>.bin"；memfd 的镜像路径来自
    // readlink("/proc/self/fd/N")，内核一定给它加上 " (deleted)" 后缀
    // （"/memfd:.art_cache_<pid>_<idx>.bin (deleted)"）。两种都要认，否则所有
    // memfd 槽在下游（fd 身份修正、gate 的 fstat 改写）一律被当成"不是镜像"。
    if (strcmp(p, ".bin") == 0) {
        // 磁盘镜像：路径到此为止。
    } else if (strcmp(p, ".bin (deleted)") == 0) {
        // memfd 镜像：后面还有 " (deleted)"。
    } else {
        return SIZE_MAX;
    }
    if (index >= image_module_count()) {
        return SIZE_MAX;
    }
    const SnapshotSlot &slot = g_slots[index];
    if (!slot.ready.load(std::memory_order_acquire) || slot.path[0] == '\0') {
        return SIZE_MAX;
    }
    return static_cast<size_t>(index);
}

size_t prepare_image_files() {
    std::lock_guard<std::mutex> lock(g_slot_mutex);
    const size_t count = image_module_count();
    for (size_t i = 0; i < count; ++i) {
        init_slot_locked(i);
    }
    if (g_ready_count != 0) {
        LOGI("crc: %zu/%zu module image container(s) created", g_ready_count, count);
    }
    return g_ready_count;
}

size_t ready_image_file_count() {
    std::lock_guard<std::mutex> lock(g_slot_mutex);
    return g_ready_count;
}

bool image_container_active(size_t module_index) {
    if (module_index >= kMaxSlots) {
        return false;
    }
    // 只读 ready 这个原子量，不取锁：判据要在内存读取热路径上被调用。
    // path 在 ready 发布之前写好、之后不再改写，所以这里看到的 ready 一定
    // 配得上一个可用的路径。
    const SnapshotSlot &slot = g_slots[module_index];
    return slot.ready.load(std::memory_order_acquire);
}

bool ensure_image_container(size_t module_index) {
    if (module_index >= kMaxSlots || module_index >= image_module_count()) {
        return false;
    }
    if (g_slots[module_index].ready.load(std::memory_order_acquire)) {
        return true;
    }
    std::lock_guard<std::mutex> lock(g_slot_mutex);
    return init_slot_locked(module_index);
}

}  // namespace box::crc
