#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc_snapshot.h"

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/syscall.h>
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

namespace box::crc {
namespace {

constexpr size_t kMaxSlots = kMaxImageModules;
constexpr size_t kMaxAppDirs = 6;

// 镜像容器比模块文件本身多留一点尾部（不写内容，sparse 零页）。
//
// 检测方枚举 /proc/self/fd 和应用目录时，常用“大小正好等于 libc”作为判据；
// 多出来的 slack 让 st_size 与真实模块文件不一致，同时不影响按文件偏移读取
// 任何 PT_LOAD 区间（读到的仍是同样的字节）。
constexpr off_t kImageSlackBytes = 4096;

off_t image_container_size(const ImageModule *module) {
    return static_cast<off_t>(module->file_size) + kImageSlackBytes;
}

// memfd 与磁盘镜像用同一套命名，便于 module_index_for_image_path 反查。
void image_file_name(char *buffer, size_t size, size_t index, const char *suffix) {
    const int pid = static_cast<int>(syscall(__NR_getpid));
    snprintf(buffer, size, ".art_cache_%d_%zu.%s", pid, index, suffix);
}

struct SnapshotSlot {
    bool ready = false;
    bool filled = false;  // 至少成功填过一次内容；没填过的空文件不能交出去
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
char g_tmp_dir[PATH_MAX] = {};
size_t g_ready_count = 0;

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

// 生成一个模块的镜像内容：磁盘文件原样，再让所有 PT_LOAD 区间被当前内存覆盖。
//
// 内存里的 hook 补丁（Dobby 在函数入口写的跳转）都落在可执行段，所以这些区间
// 会被“活内存”覆盖；.got/.data 这类可写段也必须覆盖成活内存——检测方从镜像
// 文件里读 GOT 时，看到的是已经重定位过的指针，而不是磁盘上的旧值。
bool fill_image_locked(size_t module_index, int fd) {
    const ImageModule *module = image_module_at(module_index);
    if (module == nullptr || fd < 0) {
        return false;
    }
    if (syscall(__NR_ftruncate, fd, image_container_size(module)) != 0) {
        return false;
    }

    // 磁盘内容按块 pread + pwrite 搬运，不在进程里留下模块文件的映射。
    uint8_t chunk[16384];
    size_t copied = 0;
    while (copied < module->file_size) {
        size_t step = module->file_size - copied;
        if (step > sizeof(chunk)) {
            step = sizeof(chunk);
        }
        if (!read_image_bytes(module_index, static_cast<uint64_t>(copied), chunk, step)) {
            return false;
        }
        if (!write_all_at(fd, chunk, step, static_cast<uint64_t>(copied))) {
            return false;
        }
        copied += step;
    }

    size_t range_count = 0;
    const ImageRange *ranges = image_ranges(&range_count);
    if (ranges == nullptr) {
        return true;
    }
    for (size_t i = 0; i < range_count; ++i) {
        const ImageRange &range = ranges[i];
        if (range.module != module_index) {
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
        if (!write_all_at(fd, reinterpret_cast<const void *>(range.begin), length,
                          range.file_offset)) {
            return false;
        }
    }

    // 抽查：镜像里每个区间的前 16 字节是否等于当前内存。前几次刷新才打，用来
    // 区分“镜像没生成对”和“检测方读到的根本不是镜像”这两种情况。
    static std::atomic<int> verify_logs{0};
    if (verify_logs.fetch_add(1, std::memory_order_relaxed) < 3) {
        size_t verified = 0;
        size_t mismatched = 0;
        for (size_t i = 0; i < range_count; ++i) {
            const ImageRange &range = ranges[i];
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
                LOGW("crc: image mismatch for %s at file offset %lx" ,module->name, range.file_offset);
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
    const ImageModule *module = image_module_at(index);
    if (module == nullptr) {
        return false;
    }
    char name[64];
    image_file_name(name, sizeof(name), index, "bin");
    const int fd = create_memfd(name);
    if (fd < 0) {
        return false;
    }
    if (syscall(__NR_ftruncate, fd, image_container_size(module)) != 0) {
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
    const ImageModule *module = image_module_at(index);
    if (module == nullptr) {
        return false;
    }
    // 镜像放在 cache/ 下的一个子目录里：完整性检测常见做法是 getdents64 只扫
    // 一层目录，遇到子目录（不是 regular file）就跳过；同时文件名刻意不含任何
    // 与“crc / 镜像”相关的字样。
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
    const bool sized = syscall(__NR_ftruncate, fd, image_container_size(module)) == 0;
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
    if (slot.ready) {
        return true;
    }

    // 1) 首选应用私有目录下的真实文件：SELinux 下 untrusted_app 往往不允许按
    //    路径打开 memfd（appdomain_tmpfs），而自己的数据目录里的普通文件可以。
    if (init_file_slot_locked(index)) {
        if (path_is_openable(slot.path)) {
            slot.ready = true;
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
        slot.ready = true;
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
    std::lock_guard<std::mutex> lock(g_slot_mutex);
    if (module_index >= image_module_count()) {
        return nullptr;
    }
    SnapshotSlot &slot = g_slots[module_index];
    if (!slot.ready && !init_slot_locked(module_index)) {
        return nullptr;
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
        if (!slot.filled) {
            // 还没成功填过：把空文件/半成品交出去只会让检测方读到全零，不如不重定向。
            return nullptr;
        }
        return slot.path;
    }
    slot.filled = true;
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
    const char *marker = strstr(path, ".art_cache_");
    if (marker == nullptr) {
        return SIZE_MAX;
    }
    int pid = 0;
    unsigned long long index = 0;
    if (sscanf(marker, ".art_cache_%d_%llu.bin", &pid, &index) != 2) {
        return SIZE_MAX;
    }
    if (index >= image_module_count()) {
        return SIZE_MAX;
    }
    std::lock_guard<std::mutex> lock(g_slot_mutex);
    const SnapshotSlot &slot = g_slots[index];
    if (!slot.ready || slot.path[0] == '\0') {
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

}  // namespace box::crc
