#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "crc/crc.h"

#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <inttypes.h>

#include "common/syscall_util.h"
#include "common/xdl-bridge.h"
#include "log.h"
#include "syscall/syscall.h"

// C: 旧实现是 `namespace box { namespace { ... } }`，C 里改成文件级 static +
//    `box_crc_` 前缀的导出函数；导出函数签名逐字照 crc.h。

// 单个模块文件上限。真实 libc/libart 都在 2MB 上下，256MB 只是防御性上限，
// 避免被一个畸形的 dlpi_name 指到超大文件时把地址空间吃光。
#define BOX_CRC_MAX_IMAGE_BYTES (256ull * 1024 * 1024)

// 目标模块固定为这个集合（BOX_CRC_MODULES 环境变量已随依赖清理移除）。
static const char *const k_target_modules[] = {"libc.so", "libart.so"};
#define BOX_CRC_TARGET_MODULE_COUNT (sizeof(k_target_modules) / sizeof(k_target_modules[0]))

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
typedef struct image_table_t {
    box_crc_image_range_t ranges[BOX_CRC_MAX_IMAGE_RANGES];
    size_t range_count;
    box_crc_image_module_t modules[BOX_CRC_MAX_IMAGE_MODULES];
    size_t module_count;
} image_table_t;

#define BOX_CRC_TABLE_COUNT 3

static image_table_t g_tables[BOX_CRC_TABLE_COUNT];
static _Atomic size_t g_active_table;
// 每个缓冲区一套读者计数：写者据此判断哪块可以安全改写。
static _Atomic uint32_t g_reader_count[BOX_CRC_TABLE_COUNT];
static pthread_mutex_t g_table_mutex = PTHREAD_MUTEX_INITIALIZER;
static _Atomic size_t g_generation;

// 写者的草稿缓冲。image_table_t 有几百 KB（64×PATH_MAX + 768 个区间），不能放栈上
// （hook 路径栈预算按几百 KB 算）。放在 .bss 里由 g_table_mutex 保护。
static image_table_t g_draft;

static const image_table_t *active_table(void) {
    return &g_tables[atomic_load_explicit(&g_active_table, memory_order_acquire)];
}

// C: 旧的 class TableRead 用构造/析构做读者护栏，C 里没有析构函数，拆成
//    table_read_begin() / table_read_end() 手工配对。凡是 begin 之后的分支都必须
//    走到 end —— 包括提前 return 的分支。
typedef struct table_read {
    const image_table_t *table;
    size_t index;
} table_read_t;

// 热路径读者护栏：保证写者不会在读者使用期间覆盖它正在读的那块缓冲区。代价是两次
// 原子自增/自减加三次原子读（无锁、无系统调用）。
static table_read_t table_read_begin(void) {
    table_read_t view;
    view.table = NULL;
    view.index = 0;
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
        size_t index = atomic_load_explicit(&g_active_table, memory_order_acquire);
        size_t generation = atomic_load_explicit(&g_generation, memory_order_acquire);
        atomic_fetch_add_explicit(&g_reader_count[index], 1u, memory_order_acq_rel);
        if (atomic_load_explicit(&g_active_table, memory_order_acquire) == index &&
            atomic_load_explicit(&g_generation, memory_order_acquire) == generation) {
            view.index = index;
            view.table = &g_tables[index];
            return view;
        }
        atomic_fetch_sub_explicit(&g_reader_count[index], 1u, memory_order_acq_rel);
        if ((retry & 15) == 15) {
            sched_yield();
        }
    }
}

static void table_read_end(table_read_t *view) {
    atomic_fetch_sub_explicit(&g_reader_count[view->index], 1u, memory_order_acq_rel);
}

// 等某一块缓冲区的读者退出。读者在 pread 期间可能持有很久，所以只做有界等待：超时
// 就报告“这块现在不能用”，由调用方换一块，绝不无界阻塞在 hook 路径上。上界约
// 2000 轮自旋 + 20×2ms ≈ 45ms。
static bool wait_for_table_readers(size_t index) {
    for (int round = 0; round < 2000; ++round) {
        if (atomic_load_explicit(&g_reader_count[index], memory_order_acquire) == 0u) {
            return true;
        }
        if ((round & 63) == 0) {
            sched_yield();
        }
    }
    for (int round = 0; round < 20; ++round) {
        if (atomic_load_explicit(&g_reader_count[index], memory_order_acquire) == 0u) {
            return true;
        }
        // C: 旧的聚合初始化 `struct timespec pause { 0, 2000000 };`.
        struct timespec pause;
        pause.tv_sec = 0;
        pause.tv_nsec = 2000000;
        syscall(__NR_nanosleep, &pause, NULL);
    }
    return atomic_load_explicit(&g_reader_count[index], memory_order_acquire) == 0u;
}

// 把 draft 发布成新的活动表。调用方必须已持有 g_table_mutex。返回 false 表示所有
// 候选缓冲区都正被读者长期占用，本次发布放弃（调用方保留 draft，下一轮再试；宁可
// 少索引一个模块，也不要让读者读到写了一半的表）。
static bool publish_table(const image_table_t *draft) {
    size_t active = atomic_load_explicit(&g_active_table, memory_order_acquire);
    // 候选只从“非活动”缓冲区里挑：活动表是读者随时可能进来的那块，永远不能当作写
    // 目标（step 从 1 起、到 kTableCount-1 止，正好绕开 active）。
    for (size_t attempt = 0; attempt < 2; ++attempt) {
        for (size_t step = 1; step < BOX_CRC_TABLE_COUNT; ++step) {
            size_t candidate = (active + step) % BOX_CRC_TABLE_COUNT;
            if (atomic_load_explicit(&g_reader_count[candidate], memory_order_acquire) != 0u) {
                continue;
            }
            if (!wait_for_table_readers(candidate)) {
                continue;
            }
            // C: `g_tables[candidate] = draft;` —— 结构体整体赋值语义，C 里用 memcpy。
            memcpy(&g_tables[candidate], draft, sizeof(g_tables[candidate]));
            atomic_store_explicit(&g_active_table, candidate, memory_order_release);
            atomic_fetch_add_explicit(&g_generation, 1u, memory_order_release);
            return true;
        }
        sched_yield();
    }
    return false;
}

static bool equals_ignore_case(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

static const char *path_basename(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

static bool module_wanted(const char *path) {
    const char *base = path_basename(path);
    for (size_t i = 0; i < BOX_CRC_TARGET_MODULE_COUNT; ++i) {
        const char *name = k_target_modules[i];
        if (equals_ignore_case(name, base) || strcmp(name, path) == 0) {
            return true;
        }
    }
    return false;
}

// 裸 openat：io 模块已经 hook 了 libc 的 open/openat，这里必须绕过它，否则拿到的
// 可能是被重定向过的文件。
static int raw_open_readonly(const char *path) {
    return (int)syscall(__NR_openat, AT_FDCWD, path, O_RDONLY | O_CLOEXEC);
}

static bool raw_fstat(int fd, struct stat *st) {
    return syscall(__NR_fstat, fd, st) == 0;
}

static void raw_close(int fd) {
    // 不能裸关：本文件拿到的 fd 号可能是刚从 Parcel / unique_fd 手里退出来的，靠
    // android_fdsan_close_with_tag 关闭才能同时清掉用户态 tag 表。见
    // common/syscall_util.c 顶部关于 fdsan 的说明。
    sys_close(fd);
}

static bool pread_full(int fd, uint64_t offset, void *buffer, size_t length);

// 路径是否等于模块路径（允许 maps 里的 " (deleted)" 后缀）。按模块路径长度做前缀
// 比较，避免走两次 strlen。
static bool path_equals_module(const char *path, const char *module_path) {
    size_t length = strlen(module_path);
    if (length == 0 || strncmp(path, module_path, length) != 0) {
        return false;
    }
    const char *rest = path + length;
    return *rest == '\0' || strcmp(rest, " (deleted)") == 0;
}

typedef struct load_bias_context_t {
    const char *path;
    uintptr_t found;
} load_bias_context_t;

// 从 /proc/self/maps 求一个已加载模块的 load bias。
//
// 为什么不用 dl_iterate_phdr：追加索引发生在巡检线程里，此刻 dlopen 可能正在进行，
// linker 的 phdr 结构尚未完成发布（会拿到 dlpi_addr=0 或者半截表）。maps 里那条
// offset==0 的映射起点就等于 ELF 头地址，也就是 load bias；这是内核视角的事实，不受
// linker 状态影响。
//
// 匹配按路径做（容忍 "(deleted)" 后缀），并要求 offset==0：只有 offset==0 的那条映射
// 起点才是 ELF 头，其余 PT_LOAD 映射的起点都是 base+vaddr。
static bool visit_load_bias(const box_syscall_maps_entry_t *entry, void *context) {
    load_bias_context_t *load = (load_bias_context_t *)context;
    if (entry->path[0] != '/') {
        return true;
    }
    // C: 旧的 `std::string stripped = Syscall::strip_deleted_suffix(entry.path);`
    //    换成调用方提供缓冲的 C 版本。
    char stripped[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, stripped, sizeof(stripped));
    if (!path_equals_module(stripped, load->path)) {
        return true;
    }
    if (entry->offset != 0) {
        return true;
    }
    load->found = (uintptr_t)entry->start;
    return false;  // 找到了，停止遍历
}

static uintptr_t module_load_bias(const char *path) {
    if (path == NULL || path[0] != '/') {
        return 0;
    }
    load_bias_context_t load;
    load.path = path;
    load.found = 0;
    box_syscall_for_each_maps_entry(visit_load_bias, &load);
    return load.found;
}

typedef struct scan_state_t {
    // 遍历结果先写进草稿表，全部收集完再一次性发布：读者在任何时刻看到的都是一张
    // 自洽的表，不会看到“模块已加、区间还没填”的中间态。
    image_table_t *draft;
} scan_state_t;

// 为单个模块建立索引。
static int collect_module(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    scan_state_t *state = (scan_state_t *)data;
    if (state == NULL || info == NULL || info->dlpi_phdr == NULL || info->dlpi_phnum == 0) {
        return 0;
    }

    // dlpi_name 为空表示主可执行文件、"/xxx" 之外的写法是 [vdso]/[anon:...] 一类，
    // 两者都没有对应的磁盘模块文件。
    const char *name = info->dlpi_name;
    if (name == NULL || name[0] != '/') {
        return 0;
    }

    char path[PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s", name);
    if (written <= 0 || (size_t)written >= sizeof(path)) {
        return 0;
    }
    if (!module_wanted(path)) {
        return 0;
    }

    // 不同 namespace 里的同名文件可能被 dl_iterate_phdr 给到多次，按路径去重。
    image_table_t *draft = state->draft;
    for (size_t i = 0; i < draft->module_count; ++i) {
        if (strcmp(draft->modules[i].path, path) == 0) {
            return 0;
        }
    }

    if (draft->module_count >= BOX_CRC_MAX_IMAGE_MODULES) {
        LOGW("crc: module table full, %s skipped", path);
        return 0;
    }

    int fd = raw_open_readonly(path);
    if (fd < 0) {
        LOGW("crc: open %s failed: %s", path, strerror(errno));
        return 0;
    }
    struct stat st;
    memset(&st, 0, sizeof(st));
    if (!raw_fstat(fd, &st) || st.st_size <= 0) {
        raw_close(fd);
        return 0;
    }
    if ((uint64_t)st.st_size > BOX_CRC_MAX_IMAGE_BYTES) {
        LOGW("crc: %s too large (%" PRIu64 " bytes), skipped", path,
             (uint64_t)st.st_size);
        raw_close(fd);
        return 0;
    }
    size_t image_size = (size_t)st.st_size;

    size_t module_index = draft->module_count;
    size_t added = 0;
    for (size_t i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_LOAD) {
            continue;
        }
        if (ph->p_memsz == 0 || ph->p_filesz == 0) {
            continue;
        }
        if ((uint64_t)ph->p_offset > (uint64_t)st.st_size) {
            continue;
        }
        if ((uint64_t)ph->p_filesz > (uint64_t)st.st_size - (uint64_t)ph->p_offset) {
            // 文件被截断，索引不可信，整段丢弃。
            LOGW("crc: %s PT_LOAD beyond EOF, skipped", path);
            continue;
        }
        if (draft->range_count >= BOX_CRC_MAX_IMAGE_RANGES) {
            LOGW("crc: range table full, %s partially indexed", path);
            break;
        }
        box_crc_image_range_t *range = &draft->ranges[draft->range_count];
        range->begin = (uintptr_t)info->dlpi_addr + (uintptr_t)ph->p_vaddr;
        range->end = range->begin + (uintptr_t)ph->p_memsz;
        range->file_offset = (uintptr_t)ph->p_offset;
        range->file_size = (size_t)ph->p_filesz;
        range->module = module_index;
        // 可写段也进索引：自读还原跳过它，但“磁盘 -> 内存”的镜像文件要用活内存
        // 覆盖它（否则检测方从镜像文件里读到的 GOT 是未重定位的旧值）。
        range->writable = (ph->p_flags & PF_W) != 0;
        ++draft->range_count;
        ++added;
    }

    if (added == 0) {
        raw_close(fd);
        return 0;
    }

    box_crc_image_module_t *module = &draft->modules[module_index];
    snprintf(module->name, sizeof(module->name), "%s", path_basename(path));
    snprintf(module->path, sizeof(module->path), "%s", path);
    module->base = (uintptr_t)info->dlpi_addr;
    module->file_size = image_size;
    module->dev = (uint64_t)st.st_dev;
    module->ino = (uint64_t)st.st_ino;
    // 索引建好就关掉 fd：不保留任何“大小等于 libc 的常开文件描述符”。
    raw_close(fd);
    ++draft->module_count;

    LOGD("crc: indexed %zu PT_LOAD range(s) from %s", added, path);
    return 0;
}

// 安装阶段把目标模块在 maps / dl_iterate_phdr 里的所有映射打出来。
//
// 检测方（以及本模块的 README）都把“同一 libc 出现多条 offset==0 的映射”当成重复
// 加载的强信号；出现多余映射时日志能直接看出是谁、在哪一段，而不是只看到一句“CRC
// 不一致”。
typedef struct mapping_log_context_t {
    const image_table_t *table;
    size_t *entries;
} mapping_log_context_t;

static bool visit_module_mapping(const box_syscall_maps_entry_t *entry, void *context) {
    mapping_log_context_t *log = (mapping_log_context_t *)context;
    if (entry->path[0] != '/') {
        return true;
    }
    // 只按 basename 比：同一文件的不同路径写法（/system 软链、/apex 真身、检查方自己
    // 拷贝出来的副本）都要打出来，否则“多一条映射”只知其然。
    char stripped[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, stripped, sizeof(stripped));
    const char *name = box_syscall_basename_of(stripped);
    for (size_t i = 0; i < log->table->module_count; ++i) {
        if (strcmp(name, log->table->modules[i].name) != 0) {
            continue;
        }
        ++log->entries[i];
        LOGI("crc: maps %s [%#" PRIxPTR "-%#" PRIxPTR "] off=%#" PRIx64 " perm=%s path=%s",
             log->table->modules[i].name, entry->start, entry->end,
             (uint64_t)entry->offset, entry->perm, entry->path);
        break;
    }
    return true;
}

typedef struct phdr_probe_t {
    const char *path;
    uintptr_t addr;
    bool found;
} phdr_probe_t;

static int probe_phdr(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    phdr_probe_t *probe = (phdr_probe_t *)data;
    if (info == NULL || info->dlpi_name == NULL || probe == NULL) {
        return 0;
    }
    if (strcmp(info->dlpi_name, probe->path) != 0) {
        return 0;
    }
    probe->addr = (uintptr_t)info->dlpi_addr;
    probe->found = true;
    return 1;
}

static void log_module_mappings(void) {
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    size_t modules = table->module_count;
    if (modules == 0) {
        table_read_end(&view);
        return;
    }

    // C: 旧的 `size_t entries[Crc::kMaxImageModules] = {};` 直接沿用定长 C 数组。
    size_t entries[BOX_CRC_MAX_IMAGE_MODULES];
    size_t ranges_per_module[BOX_CRC_MAX_IMAGE_MODULES];
    memset(entries, 0, sizeof(entries));
    memset(ranges_per_module, 0, sizeof(ranges_per_module));
    for (size_t i = 0; i < table->range_count; ++i) {
        if (table->ranges[i].module < modules) {
            ++ranges_per_module[table->ranges[i].module];
        }
    }

    mapping_log_context_t log;
    log.table = table;
    log.entries = entries;
    box_syscall_for_each_maps_entry(visit_module_mapping, &log);

    for (size_t i = 0; i < modules; ++i) {
        phdr_probe_t probe;
        memset(&probe, 0, sizeof(probe));
        probe.path = table->modules[i].path;
        // 走 xDL 的枚举：这里的用途是「同一 libc 出现多条 offset==0 映射」这类诊断，
        // 而命名空间受限的进程里 dl_iterate_phdr 本身就可能给出残缺结果。
        // XDL_FULL_PATHNAME：probe_phdr 按完整路径比较，默认模式只有 basename。
        box_xdl_iterate(probe_phdr, &probe, XDL_FULL_PATHNAME);
        LOGI("crc: module %s: maps entries=%zu, indexed ranges=%zu, maps base=%#" PRIxPTR
             ", phdr base=%#" PRIxPTR "%s",
             table->modules[i].name, entries[i], ranges_per_module[i], table->modules[i].base,
             probe.addr, probe.found ? "" : " (not in dl_iterate_phdr)");
        if (entries[i] > 1) {
            LOGW("crc: %s has %zu maps entries; the detector may flag duplicate mappings",
                 table->modules[i].name, entries[i]);
        }
    }
    table_read_end(&view);
}

// 从 fd 读满 [offset, offset+length)。EINTR 重试，短读继续补。
static bool pread_full(int fd, uint64_t offset, void *buffer, size_t length) {
    uint8_t *cursor = (uint8_t *)buffer;
    size_t done = 0;
    while (done < length) {
        long got = syscall(__NR_pread64, fd, cursor + done, length - done,
                           (off_t)(offset + done));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (got == 0) {
            return false;
        }
        done += (size_t)got;
    }
    return true;
}

// 返回第一个 end > address 的区间下标。
static size_t first_range_after(const image_table_t *table, uintptr_t address) {
    size_t lo = 0;
    size_t hi = table->range_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (table->ranges[mid].end <= address) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

// C: 旧的 `std::sort(..., range_before)` 换成 qsort 比较器；只按 begin 升序，
//    与旧实现的排序键完全一致。
static int range_compare(const void *lhs, const void *rhs) {
    const box_crc_image_range_t *a = (const box_crc_image_range_t *)lhs;
    const box_crc_image_range_t *b = (const box_crc_image_range_t *)rhs;
    if (a->begin < b->begin) {
        return -1;
    }
    if (a->begin > b->begin) {
        return 1;
    }
    return 0;
}

size_t box_crc_prepare_images(void) {
    // 允许重复调用：只有第一次会真正建立索引（preload_init 用 Hook::Once 保证，这里
    // 再加一道防御，避免清空已发布的热路径数据）。
    if (box_crc_image_range_count() != 0) {
        return box_crc_image_range_count();
    }

    pthread_mutex_lock(&g_table_mutex);
    if (box_crc_image_range_count() != 0) {
        size_t count = box_crc_image_range_count();
        pthread_mutex_unlock(&g_table_mutex);
        return count;
    }

    image_table_t *draft = &g_draft;
    memset(draft, 0, sizeof(*draft));
    scan_state_t state;
    state.draft = draft;

    // XDL_FULL_PATHNAME 不是可选项：collect_module 的入参判据是 `dlpi_name[0] == '/'`
    // （它要按路径 open 模块文件），而 linker 默认只给 basename —— 默认模式下这条会
    // 把所有系统库都判成「没有磁盘模块」，索引直接是空的。
    //
    // 走 xDL 而不是 dl_iterate_phdr 的原因：libc / libart 在 APEX 里，命名空间受限的
    // 进程里 linker 自己那条枚举可能拿不到它们；xDL 直接读 phdr + maps，不受限制。
    box_xdl_iterate(collect_module, &state, XDL_FULL_PATHNAME);

    if (draft->range_count == 0) {
        pthread_mutex_unlock(&g_table_mutex);
        return 0;
    }

    qsort(draft->ranges, draft->range_count, sizeof(draft->ranges[0]), range_compare);

    if (!publish_table(draft)) {
        // 所有缓冲区都被长期读者占着（某次 /proc/self/mem 大块读取正卡在 pread 里）。
        // 放弃本次发布比让读者读到半张表安全；索引保持原样。
        LOGW("crc: no free index buffer, publishing skipped");
        size_t count = box_crc_image_range_count();
        pthread_mutex_unlock(&g_table_mutex);
        return count;
    }
    size_t result = draft->range_count;
    LOGI("crc: %zu PT_LOAD range(s) prepared from %zu module(s)", draft->range_count,
         draft->module_count);
    log_module_mappings();
    pthread_mutex_unlock(&g_table_mutex);
    return result;
}

size_t box_crc_add_image_module(const char *path) {
    if (path == NULL || path[0] != '/') {
        return SIZE_MAX;
    }

    // 快路径：已经在表里就别再重复建索引（巡检线程每轮都会调到这里）。容器可能是上
    // 一轮建失败的（那时 SELinux/目录还没就绪），所以顺手再试一次：就绪时只是一次
    // 原子读，失败时才真的去建。
    size_t existing = box_crc_find_image_module(path);
    if (existing != SIZE_MAX) {
        box_crc_ensure_image_container(existing);
        return existing;
    }

    // 先取文件身份与 ELF 头，确认它确实是已加载的 ELF 对象，再进表发布的写临界区。
    // 读文件不持锁：open/fstat/read 都是裸 syscall，不碰 linker。
    int fd = raw_open_readonly(path);
    if (fd < 0) {
        return SIZE_MAX;
    }
    struct stat st;
    memset(&st, 0, sizeof(st));
    if (!raw_fstat(fd, &st) || st.st_size <= 0 || (uint64_t)st.st_size > BOX_CRC_MAX_IMAGE_BYTES) {
        raw_close(fd);
        return SIZE_MAX;
    }
    if (box_crc_find_image_module_by_identity((uint64_t)st.st_dev, (uint64_t)st.st_ino) !=
        SIZE_MAX) {
        // 同一 inode 已经用别的路径登记过（软链/bind mount），不重复建。
        raw_close(fd);
        return SIZE_MAX;
    }

    // 读 ELF 头解析 PT_LOAD。不用 dl_iterate_phdr：追加的 so 可能刚被 dlopen，linker
    // 内部锁不在我们控制范围内，而这里只需要文件里的段表。
    ElfW(Ehdr) eh;
    memset(&eh, 0, sizeof(eh));
    if (!pread_full(fd, 0, &eh, sizeof(eh)) || memcmp(eh.e_ident, ELFMAG, SELFMAG) != 0 ||
        (size_t)eh.e_phentsize != sizeof(ElfW(Phdr)) || eh.e_phnum == 0 || eh.e_phnum > 128) {
        raw_close(fd);
        return SIZE_MAX;
    }
    if ((uint64_t)eh.e_phoff > (uint64_t)st.st_size) {
        raw_close(fd);
        return SIZE_MAX;
    }

    ElfW(Phdr) phdrs[128];
    size_t ph_size = (size_t)eh.e_phnum * sizeof(ElfW(Phdr));
    if (!pread_full(fd, (uint64_t)eh.e_phoff, phdrs, ph_size)) {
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
        // C: 旧的 `std::lock_guard<std::mutex> lock(g_table_mutex);` 作用域到一个花
        //    括号块，C 里保持同样的作用域，块内所有提前 return 前都要手工解锁。
        pthread_mutex_lock(&g_table_mutex);

        // 取锁后复查：另一个线程可能刚刚加过同一个模块。
        size_t again = box_crc_find_image_module(path);
        if (again != SIZE_MAX) {
            pthread_mutex_unlock(&g_table_mutex);
            return again;
        }
        const image_table_t *current = active_table();
        if (current->module_count >= BOX_CRC_MAX_IMAGE_MODULES) {
            LOGW("crc: module table full, %s not mirrored", path);
            pthread_mutex_unlock(&g_table_mutex);
            return SIZE_MAX;
        }

        image_table_t *draft = &g_draft;
        memcpy(draft, current, sizeof(*draft));
        module_index = draft->module_count;
        size_t added = 0;
        for (size_t i = 0; i < (size_t)eh.e_phnum; ++i) {
            const ElfW(Phdr) *ph = &phdrs[i];
            if (ph->p_type != PT_LOAD || ph->p_memsz == 0 || ph->p_filesz == 0) {
                continue;
            }
            if ((uint64_t)ph->p_offset > (uint64_t)st.st_size ||
                (uint64_t)ph->p_filesz > (uint64_t)st.st_size - (uint64_t)ph->p_offset) {
                continue;
            }
            if (draft->range_count >= BOX_CRC_MAX_IMAGE_RANGES) {
                LOGW("crc: range table full, %s partially indexed", path);
                break;
            }
            box_crc_image_range_t *range = &draft->ranges[draft->range_count];
            range->begin = base + (uintptr_t)ph->p_vaddr;
            range->end = range->begin + (uintptr_t)ph->p_memsz;
            range->file_offset = (uintptr_t)ph->p_offset;
            range->file_size = (size_t)ph->p_filesz;
            range->module = module_index;
            range->writable = (ph->p_flags & PF_W) != 0;
            ++draft->range_count;
            ++added;
        }

        if (added == 0) {
            pthread_mutex_unlock(&g_table_mutex);
            return SIZE_MAX;
        }

        box_crc_image_module_t *module = &draft->modules[module_index];
        snprintf(module->name, sizeof(module->name), "%s", path_basename(path));
        snprintf(module->path, sizeof(module->path), "%s", path);
        module->base = base;
        module->file_size = (size_t)st.st_size;
        module->dev = (uint64_t)st.st_dev;
        module->ino = (uint64_t)st.st_ino;
        ++draft->module_count;

        // 区间表必须保持按 begin 升序：touches_image / sanitize_memory 全靠二分定位。
        // 新增区间数量很少（一个 so 通常 3~4 段），插入排序比整体 sort 省。
        //
        // C: 旧实现用指针区间 [begin + (range_count - added), end)；C 里改成下标循
        //    环，语义不变。
        size_t insert_from = draft->range_count - added;
        for (size_t it = insert_from; it < draft->range_count; ++it) {
            box_crc_image_range_t key = draft->ranges[it];
            size_t pos = it;
            while (pos != 0 && draft->ranges[pos - 1].begin > key.begin) {
                draft->ranges[pos] = draft->ranges[pos - 1];
                --pos;
            }
            draft->ranges[pos] = key;
        }

        if (!publish_table(draft)) {
            // 没抢到可写的缓冲区：放弃这次注册，不要留下“模块已进表但索引还是旧的”
            // 这种半状态。巡检线程下一轮会重试。
            LOGW("crc: no free index buffer, %s not mirrored this round", path);
            pthread_mutex_unlock(&g_table_mutex);
            return SIZE_MAX;
        }
        LOGI("crc: mirroring %s (%zu PT_LOAD range(s), %zu module(s) total)", path, added,
             draft->module_count);
        pthread_mutex_unlock(&g_table_mutex);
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
    if (!box_crc_ensure_image_container(module_index)) {
        LOGD("crc: image container for %s not ready yet", path);
    }
    return module_index;
}

size_t box_crc_image_generation(void) {
    return atomic_load_explicit(&g_generation, memory_order_acquire);
}

size_t box_crc_image_range_count(void) {
    table_read_t view = table_read_begin();
    size_t count = view.table->range_count;
    table_read_end(&view);
    return count;
}

size_t box_crc_image_module_count(void) {
    table_read_t view = table_read_begin();
    size_t count = view.table->module_count;
    table_read_end(&view);
    return count;
}

const box_crc_image_module_t *box_crc_image_module_at(size_t index) {
    // 返回活动表里的地址：写者只覆盖非活动缓冲区，因此单次发布内内容稳定。但运行期
    // 追加模块会整体替换表，所以这个指针只在当前调用栈内可用——需要长期有效（交给
    // 内核）的路径用 copy_image_module_path()。
    const image_table_t *table = active_table();
    if (index >= table->module_count) {
        return NULL;
    }
    return &table->modules[index];
}

bool box_crc_copy_image_module_path(size_t index, char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return false;
    }
    out[0] = '\0';
    // 持读者护栏：拷贝期间写者不会覆盖这张表，与 sanitize_memory 的热路径用同一个
    // 护栏，不额外加锁。
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    if (index >= table->module_count) {
        table_read_end(&view);
        return false;
    }
    size_t length = strnlen(table->modules[index].path, sizeof(table->modules[index].path));
    if (length == 0 || length >= capacity) {
        table_read_end(&view);
        return false;
    }
    memcpy(out, table->modules[index].path, length);
    out[length] = '\0';
    table_read_end(&view);
    return true;
}

bool box_crc_copy_image_module(size_t index, box_crc_image_module_t *out) {
    if (out == NULL) {
        return false;
    }
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    if (index >= table->module_count) {
        table_read_end(&view);
        return false;
    }
    // C: `*out = table.modules[index];` —— 结构体赋值，C 里等价。
    memcpy(out, &table->modules[index], sizeof(*out));
    table_read_end(&view);
    return true;
}

bool box_crc_image_module_size_matches(uint64_t size, uint64_t slack) {
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (size == (uint64_t)table->modules[i].file_size + slack) {
            table_read_end(&view);
            return true;
        }
    }
    table_read_end(&view);
    return false;
}

bool box_crc_image_module_name_matches(const char *basename) {
    if (basename == NULL || basename[0] == '\0') {
        return false;
    }
    char first = basename[0];
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (table->modules[i].name[0] == first &&
            strcmp(table->modules[i].name, basename) == 0) {
            table_read_end(&view);
            return true;
        }
    }
    table_read_end(&view);
    return false;
}

const box_crc_image_range_t *box_crc_image_ranges(size_t *count) {
    const image_table_t *table = active_table();
    if (count != NULL) {
        *count = table->range_count;
    }
    return table->range_count != 0 ? table->ranges : NULL;
}

size_t box_crc_copy_image_ranges(box_crc_image_range_t *out, size_t capacity) {
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    size_t count = table->range_count;
    if (out == NULL || capacity == 0) {
        table_read_end(&view);
        return count;
    }
    size_t copied = count < capacity ? count : capacity;
    if (copied != 0) {
        memcpy(out, table->ranges, copied * sizeof(box_crc_image_range_t));
    }
    table_read_end(&view);
    return copied;
}

size_t box_crc_find_image_module(const char *path) {
    if (path == NULL || path[0] != '/') {
        return SIZE_MAX;
    }
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (path_equals_module(path, table->modules[i].path)) {
            table_read_end(&view);
            return i;
        }
    }
    table_read_end(&view);
    return SIZE_MAX;
}

size_t box_crc_find_image_module_by_identity(uint64_t dev, uint64_t ino) {
    if (dev == 0 || ino == 0) {
        return SIZE_MAX;
    }
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    for (size_t i = 0; i < table->module_count; ++i) {
        if (table->modules[i].dev == dev && table->modules[i].ino == ino) {
            table_read_end(&view);
            return i;
        }
    }
    table_read_end(&view);
    return SIZE_MAX;
}

// ---------------------------------------------------------------------------
// ImageReader：一次打开、多次读取
//
// C: 旧实现是有析构函数的类（析构即 close(fd)），C 里没有析构函数 —— **每个调用方
//    在所有提前返回路径上都必须显式 box_crc_image_reader_release()**。这是本文件最
//    容易漏的地方（旧代码靠析构自动兜住）。
// ---------------------------------------------------------------------------

void box_crc_image_reader_init(box_crc_image_reader_t *reader) {
    if (reader == NULL) {
        return;
    }
    reader->fd = -1;
}

void box_crc_image_reader_release(box_crc_image_reader_t *reader) {
    if (reader == NULL) {
        return;
    }
    if (reader->fd >= 0) {
        raw_close(reader->fd);
        reader->fd = -1;
    }
}

bool box_crc_image_reader_open(box_crc_image_reader_t *reader, size_t module_index) {
    if (reader == NULL) {
        return false;
    }
    box_crc_image_reader_release(reader);
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    if (module_index >= table->module_count) {
        table_read_end(&view);
        return false;
    }
    reader->fd = raw_open_readonly(table->modules[module_index].path);
    table_read_end(&view);
    return reader->fd >= 0;
}

bool box_crc_image_reader_read(box_crc_image_reader_t *reader, uint64_t offset, void *buffer,
                               size_t length) {
    if (reader == NULL) {
        return false;
    }
    if (buffer == NULL || length == 0) {
        return true;
    }
    if (reader->fd < 0) {
        return false;
    }
    return pread_full(reader->fd, offset, buffer, length);
}

bool box_crc_image_reader_is_open(const box_crc_image_reader_t *reader) {
    return reader != NULL && reader->fd >= 0;
}

int box_crc_image_reader_native_fd(const box_crc_image_reader_t *reader) {
    return reader != NULL ? reader->fd : -1;
}

bool box_crc_read_image_bytes(size_t module_index, uint64_t offset, void *buffer,
                              size_t length) {
    if (buffer == NULL || length == 0) {
        return true;
    }
    char path[PATH_MAX];
    {
        table_read_t view = table_read_begin();
        const image_table_t *table = view.table;
        if (module_index >= table->module_count) {
            table_read_end(&view);
            return false;
        }
        snprintf(path, sizeof(path), "%s", table->modules[module_index].path);
        table_read_end(&view);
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

bool box_crc_touches_image(uintptr_t address, size_t length) {
    if (length == 0) {
        return false;
    }
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    size_t count = table->range_count;
    if (count == 0) {
        table_read_end(&view);
        return false;
    }
    uintptr_t end = address + length;
    if (end < address) {
        table_read_end(&view);
        return false;
    }
    for (size_t i = first_range_after(table, address); i < count; ++i) {
        if (table->ranges[i].begin >= end) {
            break;
        }
        if (address < table->ranges[i].end && !table->ranges[i].writable &&
            !box_crc_image_container_active(table->ranges[i].module)) {
            // 与 sanitize_memory 用同一个判据：容器就绪的模块本来就不会被改写，这里
            // 不要报 true，否则 crc_memread 会为它白白发一次 readlinkat 去确认“这个
            // fd 是不是 /proc/<pid>/mem”。
            table_read_end(&view);
            return true;
        }
    }
    table_read_end(&view);
    return false;
}

void box_crc_sanitize_memory(uintptr_t address, void *buffer, size_t length) {
    if (buffer == NULL || length == 0) {
        return;
    }
    table_read_t view = table_read_begin();
    const image_table_t *table = view.table;
    size_t count = table->range_count;
    if (count == 0) {
        table_read_end(&view);
        return;
    }
    uintptr_t end = address + length;
    if (end < address) {
        table_read_end(&view);
        return;
    }

    size_t lo = first_range_after(table, address);

    // 一次读取常常横跨同一个模块的好几个 PT_LOAD 区间；不要每段都 open/pread/close
    // 一遍。
    //
    // C: 旧的析构函数负责 close(fd)。这里必须自己 release：循环内只有 continue /
    //    break、没有提前 return，所以单出口释放就够，但顺序必须是先 release 再
    //    table_read_end（读者护栏要一直罩住 reader 使用的表内容）。
    box_crc_image_reader_t reader;
    box_crc_image_reader_init(&reader);
    size_t reader_module = SIZE_MAX;

    uint8_t *dst = (uint8_t *)buffer;
    for (size_t i = lo; i < count; ++i) {
        const box_crc_image_range_t *range = &table->ranges[i];
        if (range->begin >= end) {
            break;
        }
        if (range->writable) {
            // 可写段（GOT/.data）运行期内容与磁盘不同，替换会破坏语义。
            continue;
        }
        if (box_crc_image_container_active(range->module)) {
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
        // C: `std::max(address, range.begin)` / `std::min(end, range.end)` 换成显式
        //    比较。
        uintptr_t start = address > range->begin ? address : range->begin;
        uintptr_t stop = end < range->end ? end : range->end;
        if (start >= stop) {
            continue;
        }
        uintptr_t delta = start - range->begin;
        size_t available = 0;
        if (delta < (uintptr_t)range->file_size) {
            available = range->file_size - (size_t)delta;
        }
        size_t copy = (size_t)(stop - start);
        if (copy > available) {
            copy = available;
        }
        uint8_t *out = dst + (start - address);
        if (copy != 0) {
            // 读失败时保留调用方刚读到的原始字节，绝不清零。清零是自证：真实进程里
            // 这段内存不可能整片是 0，检测方一看到成片的 0 就知道有人在改返回值。
            // 保留原字节最坏情况只是“这次没伪装成功”，而不是“主动暴露”。
            if (reader_module != range->module) {
                // 只有 open 成功才记住这个模块，否则下一段还要再试一次（镜像文件可能
                // 刚被 rename 换过，重试有机会成功）。
                if (box_crc_image_reader_open(&reader, range->module)) {
                    reader_module = range->module;
                }
            }
            if (reader_module == range->module) {
                // 磁盘字节按需 pread：本模块在 maps 里不留任何模块路径映射。
                box_crc_image_reader_read(&reader, (uint64_t)range->file_offset + delta, out,
                                          copy);
            }
        }
        if (copy < (size_t)(stop - start)) {
            // p_memsz 比 p_filesz 大的部分（.bss 尾部）在磁盘上是零。
            memset(out + copy, 0, (size_t)(stop - start) - copy);
        }
    }

    box_crc_image_reader_release(&reader);
    table_read_end(&view);
}
