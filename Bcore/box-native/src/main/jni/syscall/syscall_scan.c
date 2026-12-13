#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "syscall.h"

#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <unistd.h>

#include "../config/config.h"
#include "../log.h"
#include "BinarySyscallFinder.h"
#include "common/syscall_util.h"

// C: 旧文件是 box::Syscall 的静态成员 + 无名 namespace 里的辅助函数。C 里全部改成
//    文件作用域 static 函数，对外接口按 syscall.h 的 box_syscall_* 声明实现。
//    std::vector<ExecRange> -> box_syscall_exec_range_list_t（syscall.h 已定义），
//    std::string -> 调用方缓冲 / 堆上 strdup，std::unordered_set<std::string> ->
//    本文件的 box_syscall_str_list_t（线性查找），std::mutex -> pthread_mutex_t。

#define BOX_SYSCALL_MAPS_LINE_SIZE (PATH_MAX + 128)
#define BOX_SYSCALL_DELETED_SUFFIX " (deleted)"
#define BOX_SYSCALL_DELETED_SUFFIX_LENGTH (sizeof(BOX_SYSCALL_DELETED_SUFFIX) - 1)

// 一次安全拷贝的窗口：够大摊薄 syscall 开销，又能被 unmap 及时打断。
#define BOX_SYSCALL_SCAN_CHUNK (64u * 1024u)

// 站点可能落在块边界上，每块往前多读 16 条指令用于 x8 回溯。
#define BOX_SYSCALL_SCAN_LOOK_BEHIND 64u

// 线程局部指令缓冲的容量（字）。等价于旧实现的
// kStagingWords = (kScanChunk + kScanLookBehind) / sizeof(uint32_t)。
#define BOX_SYSCALL_STAGING_WORDS \
    ((BOX_SYSCALL_SCAN_CHUNK + BOX_SYSCALL_SCAN_LOOK_BEHIND) / sizeof(uint32_t))

static bool perm_has(const char *perm, char flag) {
    return strchr(perm, flag) != NULL;
}
static bool perm_readable(const char *perm) {
    return perm_has(perm, 'r');
}
static bool perm_executable(const char *perm) {
    return perm_has(perm, 'x');
}

static bool ranges_overlap(uintptr_t a_start, uintptr_t a_end, uintptr_t b_start,
                           uintptr_t b_end) {
    return a_start < b_end && b_start < a_end;
}

// ---------------------------------------------------------------------------
// 可执行区间表（替代 std::vector<ExecRange>）
// ---------------------------------------------------------------------------

void box_syscall_exec_range_list_clear(box_syscall_exec_range_list_t *list) {
    if (list == NULL) {
        return;
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

bool box_syscall_exec_range_list_push(box_syscall_exec_range_list_t *list, uintptr_t start,
                                      uintptr_t end) {
    if (list == NULL) {
        return false;
    }
    if (list->count >= list->capacity) {
        const size_t next = list->capacity == 0 ? 8 : list->capacity * 2;
        if (next > SIZE_MAX / sizeof(box_syscall_exec_range_t)) {
            return false;
        }
        box_syscall_exec_range_t *items =
                (box_syscall_exec_range_t *)realloc(list->items, next * sizeof(*items));
        if (items == NULL) {
            return false;
        }
        list->items = items;
        list->capacity = next;
    }
    list->items[list->count].start = start;
    list->items[list->count].end = end;
    ++list->count;
    return true;
}

// ---------------------------------------------------------------------------
// 有序字符串表（替代 std::vector<std::string> 与 std::unordered_set<std::string>）
//
// 路径长度可以超过 box_strset_t 的 256 字节键上限，所以这里用堆上 strdup + 线性
// 查找：条目数等于进程里的应用 so 数（个位数到几十），线性扫描的代价可以忽略，
// 而语义（插入去重 / 删除 / 遍历顺序）与旧实现完全一致。
// ---------------------------------------------------------------------------

typedef struct box_syscall_str_list {
    char **items;
    size_t count;
    size_t capacity;
} box_syscall_str_list_t;

static void str_list_free(box_syscall_str_list_t *list) {
    if (list == NULL) {
        return;
    }
    for (size_t i = 0; i < list->count; ++i) {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->capacity = 0;
}

static size_t str_list_index_of(const box_syscall_str_list_t *list, const char *text) {
    for (size_t i = 0; i < list->count; ++i) {
        if (strcmp(list->items[i], text) == 0) {
            return i;
        }
    }
    return SIZE_MAX;
}

static bool str_list_push(box_syscall_str_list_t *list, const char *text) {
    if (list == NULL || text == NULL) {
        return false;
    }
    if (list->count >= list->capacity) {
        const size_t next = list->capacity == 0 ? 8 : list->capacity * 2;
        if (next > SIZE_MAX / sizeof(char *)) {
            return false;
        }
        char **items = (char **)realloc(list->items, next * sizeof(*items));
        if (items == NULL) {
            return false;
        }
        list->items = items;
        list->capacity = next;
    }
    char *copy = strdup(text);
    if (copy == NULL) {
        return false;
    }
    list->items[list->count++] = copy;
    return true;
}

// 插入并返回「是不是新元素」（等价于 std::unordered_set::insert().second）。
static bool str_list_add_unique(box_syscall_str_list_t *list, const char *text) {
    if (str_list_index_of(list, text) != SIZE_MAX) {
        return false;
    }
    return str_list_push(list, text);
}

static void str_list_remove_at(box_syscall_str_list_t *list, size_t index) {
    if (list == NULL || index >= list->count) {
        return;
    }
    free(list->items[index]);
    // 保持顺序：与 std::set/std::unordered_set::erase 之后「其余元素不变」一致。
    if (index + 1 < list->count) {
        memmove(list->items + index, list->items + index + 1,
                (list->count - index - 1) * sizeof(char *));
    }
    --list->count;
}

static bool parse_maps_line(const char *line, box_syscall_maps_entry_t *entry) {
    if (line == NULL || entry == NULL) {
        return false;
    }

    unsigned long start = 0;
    unsigned long end = 0;
    unsigned long offset = 0;
    unsigned long inode = 0;
    char perm[8] = {0};
    char dev[16] = {0};
    int path_offset = 0;

    const int fields = sscanf(line, "%lx-%lx %7s %lx %15s %lu %n", &start, &end, perm, &offset,
                              dev, &inode, &path_offset);
    if (fields < 6 || end <= start) {
        return false;
    }

    entry->start = (uintptr_t)start;
    entry->end = (uintptr_t)end;
    entry->offset = (uint64_t)offset;
    memcpy(entry->perm, perm, sizeof(entry->perm));

    const char *path = (path_offset > 0 && (size_t)path_offset < strlen(line))
                               ? line + path_offset
                               : "";
    while (*path == ' ' || *path == '\t') {
        ++path;
    }

    size_t length = strcspn(path, "\r\n");
    if (length >= sizeof(entry->path)) {
        length = sizeof(entry->path) - 1;
    }
    memcpy(entry->path, path, length);
    entry->path[length] = '\0';
    return true;
}

// 热路径（Dobby 回调 / dlopen 入口）不分配堆内存，写入调用方缓冲。
//
// C: 旧实现里 strip_deleted_into（内部）与 strip_deleted_suffix（对外，返回
//    std::string）逻辑完全相同；C 里只留一个实现，即对外声明在 syscall.h 的
//    box_syscall_strip_deleted_suffix，内部各处直接调它。
const char *box_syscall_strip_deleted_suffix(const char *path, char *out, size_t capacity) {
    if (out == NULL || capacity == 0) {
        return "";
    }
    const char *source = path != NULL ? path : "";
    const size_t length = strnlen(source, capacity - 1);
    memcpy(out, source, length);
    out[length] = '\0';
    if (length > BOX_SYSCALL_DELETED_SUFFIX_LENGTH &&
        strcmp(out + length - BOX_SYSCALL_DELETED_SUFFIX_LENGTH, BOX_SYSCALL_DELETED_SUFFIX) ==
                0) {
        out[length - BOX_SYSCALL_DELETED_SUFFIX_LENGTH] = '\0';
    }
    return out;
}

static bool is_injected_library_name(const char *name) {
    return box_config_is_self_library(name);
}

static bool is_framework_owned_directory(const char *path) {
    return box_config_is_owned_directory(path);
}

static size_t compute_page_size(void) {
    const long value = sysconf(_SC_PAGESIZE);
    return value > 0 ? (size_t)value : 4096u;
}

// C: 旧实现用函数内 `static const size_t cached = compute_page_size();`（C++ 的
//    线程安全静态初始化）。C 里用 pthread_once 得到同样的「只算一次、并发安全」。
static pthread_once_t g_page_size_once = PTHREAD_ONCE_INIT;
static size_t g_page_size_cached = 0;

static void page_size_init(void) {
    g_page_size_cached = compute_page_size();
}

static int scan_ranges(const char *source, const box_syscall_exec_range_list_t *ranges,
                       box_syscall_site_visitor_t visitor) {
    int total = 0;
    bool aborted = false;
    for (size_t i = 0; i < ranges->count; ++i) {
        total += box_syscall_scan_memory_range(source, ranges->items[i].start,
                                              ranges->items[i].end, visitor, &aborted, true);
        if (aborted) {
            break;
        }
    }
    return total;
}

// ---------------------------------------------------------------------------
// dl_iterate_phdr 定位已加载模块
// ---------------------------------------------------------------------------

typedef struct box_syscall_library_match {
    uintptr_t bias;
    const void *phdr;
    size_t phnum;
    bool found;
} box_syscall_library_match_t;

typedef struct box_syscall_library_query {
    const char *wanted;
    const char *wanted_name;
    box_syscall_library_match_t exact;
    box_syscall_library_match_t by_name;
    bool name_seen;
    bool name_ambiguous;
} box_syscall_library_query_t;

static int library_callback(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_syscall_library_query_t *query = (box_syscall_library_query_t *)data;
    if (info == NULL || info->dlpi_name == NULL || info->dlpi_name[0] == '\0') {
        return 0;  // main executable 不参与 SO 匹配
    }

    char name[PATH_MAX];
    box_syscall_strip_deleted_suffix(info->dlpi_name, name, sizeof(name));

    if (strcmp(name, query->wanted) == 0) {
        query->exact.bias = (uintptr_t)info->dlpi_addr;
        query->exact.phdr = info->dlpi_phdr;
        query->exact.phnum = (size_t)info->dlpi_phnum;
        query->exact.found = true;
        return 1;
    }

    // 完整路径不同（相对路径 / 软链接）时按 basename 兜底，但要求唯一。
    if (strcmp(box_syscall_basename_of(name), query->wanted_name) == 0) {
        if (query->name_seen) {
            query->name_ambiguous = true;
        } else {
            query->by_name.bias = (uintptr_t)info->dlpi_addr;
            query->by_name.phdr = info->dlpi_phdr;
            query->by_name.phnum = (size_t)info->dlpi_phnum;
            query->by_name.found = true;
            query->name_seen = true;
        }
    }
    return 0;
}

static bool find_library_match(const char *path, box_syscall_library_match_t *out,
                               bool report_ambiguity) {
    char wanted[PATH_MAX];
    box_syscall_strip_deleted_suffix(path, wanted, sizeof(wanted));
    if (wanted[0] == '\0') {
        return false;
    }

    box_syscall_library_query_t query;
    memset(&query, 0, sizeof(query));
    query.wanted = wanted;
    query.wanted_name = box_syscall_basename_of(wanted);
    dl_iterate_phdr(library_callback, &query);

    if (query.exact.found) {
        if (out != NULL) {
            *out = query.exact;
        }
        return true;
    }
    if (!query.by_name.found) {
        return false;
    }
    if (query.name_ambiguous && report_ambiguity) {
        LOGW("syscall scan: multiple loaded libraries named %s; using the first one", wanted);
    }
    if (out != NULL) {
        *out = query.by_name;
    }
    return true;
}

// ---------------------------------------------------------------------------
// maps 遍历上下文
// ---------------------------------------------------------------------------

typedef struct box_syscall_resolve_path_context {
    uintptr_t address;
    char *out;
    size_t size;
} box_syscall_resolve_path_context_t;

// 找包含 address 的映射（要求 file offset == 0，即 ELF 头那一页）。
static bool visit_containing_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_resolve_path_context_t *ctx = (box_syscall_resolve_path_context_t *)context;
    if (ctx->address < entry->start || ctx->address >= entry->end) {
        return true;
    }
    // address 只可能落在一条映射里；命中但不是 ELF 头映射说明是模块中段。
    if (entry->offset != 0 || entry->path[0] == '\0') {
        return false;
    }
    box_syscall_strip_deleted_suffix(entry->path, ctx->out, ctx->size);
    return false;
}

typedef struct box_syscall_query_range_context {
    uintptr_t cursor;
    uintptr_t end;
    bool covered;
    bool all_executable;
    bool all_readable;
} box_syscall_query_range_context_t;

static bool visit_query_range_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_query_range_context_t *ctx = (box_syscall_query_range_context_t *)context;
    if (entry->end <= ctx->cursor) {
        return true;
    }
    if (entry->start > ctx->cursor) {
        // 中间有空洞：区间没有被完整映射，mprotect 也不会成功。
        ctx->covered = false;
        return false;
    }
    if (!perm_executable(entry->perm)) {
        ctx->all_executable = false;
    }
    if (!perm_readable(entry->perm)) {
        ctx->all_readable = false;
    }
    ctx->cursor = entry->end < ctx->end ? entry->end : ctx->end;
    return ctx->cursor < ctx->end;
}

typedef struct box_syscall_collect_maps_range_context {
    const char *wanted;
    box_syscall_exec_range_list_t *out;
} box_syscall_collect_maps_range_context_t;

static bool visit_collect_maps_range(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_collect_maps_range_context_t *ctx =
            (box_syscall_collect_maps_range_context_t *)context;
    // 扫描器要直接读内存：只接受现在就可读可执行的映射。
    if (entry->path[0] == '\0' || !perm_readable(entry->perm) || !perm_executable(entry->perm)) {
        return true;
    }
    char mapped[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, mapped, sizeof(mapped));
    if (strcmp(mapped, ctx->wanted) != 0) {
        return true;
    }
    box_syscall_exec_range_list_push(ctx->out, entry->start, entry->end);
    return true;
}

typedef struct box_syscall_page_protection_context {
    uintptr_t page_base;
    uintptr_t page_end;
    bool found;
    bool patchable;
    int protection;
} box_syscall_page_protection_context_t;

static void fill_protection(box_syscall_page_protection_context_t *ctx, const char *perm) {
    ctx->protection = 0;
    if (perm_readable(perm)) {
        ctx->protection |= PROT_READ;
    }
    if (perm_has(perm, 'w')) {
        ctx->protection |= PROT_WRITE;
    }
    if (perm_executable(perm)) {
        ctx->protection |= PROT_EXEC;
    }
}

static bool visit_prepare_page(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_page_protection_context_t *ctx =
            (box_syscall_page_protection_context_t *)context;
    if (ctx->page_base < entry->start || ctx->page_base >= entry->end) {
        return true;
    }
    // 页跨两个映射时 mprotect 会被内核拆开，直接放弃这个站点。
    if (ctx->page_end > entry->end) {
        ctx->patchable = false;
        return false;
    }
    ctx->patchable = perm_readable(entry->perm) && perm_executable(entry->perm);
    fill_protection(ctx, entry->perm);
    return false;
}

static bool visit_single_page(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_page_protection_context_t *ctx =
            (box_syscall_page_protection_context_t *)context;
    if (ctx->page_base < entry->start || ctx->page_base >= entry->end) {
        return true;
    }
    // 页跨两个映射时权限不是一个整体，放弃这一页。
    if (ctx->page_end > entry->end) {
        return false;
    }
    ctx->found = true;
    fill_protection(ctx, entry->perm);
    return false;
}

typedef struct box_syscall_candidate_context {
    const char *requested_name;
    box_syscall_str_list_t *candidates;
} box_syscall_candidate_context_t;

static bool visit_candidate_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_candidate_context_t *ctx = (box_syscall_candidate_context_t *)context;
    if (entry->path[0] == '\0' || !box_syscall_is_app_so_path(entry->path)) {
        return true;
    }

    char mapped[PATH_MAX];
    box_syscall_strip_deleted_suffix(entry->path, mapped, sizeof(mapped));
    if (strcmp(box_syscall_basename_of(mapped), ctx->requested_name) != 0) {
        return true;
    }

    str_list_add_unique(ctx->candidates, mapped);
    return true;
}

typedef struct box_syscall_java_process_context {
    bool found;
} box_syscall_java_process_context_t;

static bool visit_java_process_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_java_process_context_t *ctx = (box_syscall_java_process_context_t *)context;
    if (entry->path[0] == '\0') {
        return true;
    }
    if (strstr(entry->path, "/libart.so") != NULL ||
        strstr(entry->path, "/libandroid_runtime.so") != NULL) {
        ctx->found = true;
        return false;
    }
    return true;
}

typedef struct box_syscall_library_collect_context {
    box_syscall_str_list_t *libraries;
} box_syscall_library_collect_context_t;

static bool visit_library_entry(const box_syscall_maps_entry_t *entry, void *context) {
    box_syscall_library_collect_context_t *ctx =
            (box_syscall_library_collect_context_t *)context;
    if (entry->path[0] != '\0' && box_syscall_is_app_so_path(entry->path)) {
        char stripped[PATH_MAX];
        box_syscall_strip_deleted_suffix(entry->path, stripped, sizeof(stripped));
        str_list_add_unique(ctx->libraries, stripped);
    }
    return true;
}

// ---------------------------------------------------------------------------
// main executable 定位
// ---------------------------------------------------------------------------

static bool read_self_exe(char *out, size_t size) {
    if (out == NULL || size == 0) {
        return false;
    }
    const ssize_t length = readlink("/proc/self/exe", out, size - 1);
    if (length <= 0) {
        out[0] = '\0';
        return false;
    }
    out[length] = '\0';
    return true;
}

typedef struct box_syscall_main_lookup {
    uintptr_t bias;
    const void *phdr;
    size_t phnum;
    bool found;
} box_syscall_main_lookup_t;

static int main_phdr_callback(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_syscall_main_lookup_t *lookup = (box_syscall_main_lookup_t *)data;
    if (info == NULL || lookup == NULL) {
        return 1;
    }
    // 主程序在 dl_iterate_phdr 里是第一个条目，且 dlpi_name 为空。
    if (info->dlpi_name != NULL && info->dlpi_name[0] != '\0') {
        return 0;
    }

    lookup->bias = (uintptr_t)info->dlpi_addr;
    lookup->phdr = info->dlpi_phdr;
    lookup->phnum = (size_t)info->dlpi_phnum;
    lookup->found = true;
    return 1;
}

// ---------------------------------------------------------------------------
// maps 行缓冲
// ---------------------------------------------------------------------------

// C: 旧实现是带 append / flush 成员函数的局部结构体；C 里改成 struct + 静态函数，
//    语义（超长行整体丢弃、flush 后复位、返回 visit 的「还要继续吗」）完全一致。
typedef struct box_syscall_maps_line_buffer {
    char *data;
    size_t capacity;
    size_t length;
    bool truncated;  // 超长行整体丢弃，等换行再复位
} box_syscall_maps_line_buffer_t;

static void maps_line_buffer_append(box_syscall_maps_line_buffer_t *buffer, const char *chunk,
                                    size_t size) {
    if (buffer->truncated || size == 0) {
        return;
    }
    const size_t room = buffer->capacity - 1 - buffer->length;
    if (size > room) {
        memcpy(buffer->data + buffer->length, chunk, room);
        buffer->length += room;
        buffer->truncated = true;
        return;
    }
    memcpy(buffer->data + buffer->length, chunk, size);
    buffer->length += size;
}

static bool maps_line_buffer_flush(box_syscall_maps_line_buffer_t *buffer,
                                   box_syscall_maps_visitor_t visit, void *context) {
    bool want_more = true;
    if (!buffer->truncated && buffer->length > 0) {
        buffer->data[buffer->length] = '\0';
        box_syscall_maps_entry_t entry;
        memset(&entry, 0, sizeof(entry));
        if (parse_maps_line(buffer->data, &entry)) {
            want_more = visit(&entry, context);
        }
    }
    buffer->length = 0;
    buffer->truncated = false;
    return want_more;
}

// ---------------------------------------------------------------------------
// 扫描 / 去重
// ---------------------------------------------------------------------------

typedef struct box_syscall_scan_context {
    box_syscall_site_visitor_t visitor;
    int count;
    bool aborted;
} box_syscall_scan_context_t;

static bool scan_callback(const char *path, int syscall_number, void *site, void *userdata) {
    box_syscall_scan_context_t *context = (box_syscall_scan_context_t *)userdata;
    ++context->count;
    if (context->visitor != NULL && !context->visitor(path, syscall_number, site)) {
        context->aborted = true;
        return false;
    }
    return true;
}

// 已扫描文件去重：只有解析出可执行区间之后才标记，否则库刚 dlopen 返回、
// 还没进 dl_iterate_phdr 时会被永久漏扫。
static pthread_mutex_t g_scanned_mutex = PTHREAD_MUTEX_INITIALIZER;
static box_syscall_str_list_t g_scanned_files;

static bool claim_scan_target(const char *path) {
    pthread_mutex_lock(&g_scanned_mutex);
    const bool inserted = str_list_add_unique(&g_scanned_files, path);
    pthread_mutex_unlock(&g_scanned_mutex);
    return inserted;
}

static void release_scan_target(const char *path) {
    pthread_mutex_lock(&g_scanned_mutex);
    const size_t index = str_list_index_of(&g_scanned_files, path);
    if (index != SIZE_MAX) {
        str_list_remove_at(&g_scanned_files, index);
    }
    pthread_mutex_unlock(&g_scanned_mutex);
}

static int scan_library_exec_ranges(const char *path, box_syscall_site_visitor_t visitor,
                                    bool *found) {
    if (found != NULL) {
        *found = false;
    }
    if (visitor == NULL) {
        return 0;
    }

    box_syscall_exec_range_list_t ranges = BOX_SYSCALL_EXEC_RANGE_LIST_INIT;
    if (!box_syscall_collect_loaded_library_ranges(path, &ranges)) {
        LOGW("syscall scan: %s: no readable executable range resolved "
             "(not linker-visible and no r+x mapping in /proc/self/maps)",
             path);
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }
    if (found != NULL) {
        *found = true;
    }
    const int scanned = scan_ranges(path, &ranges, visitor);
    box_syscall_exec_range_list_clear(&ranges);
    return scanned;
}

// ---------------------------------------------------------------------------
// 补丁串行化
// ---------------------------------------------------------------------------

// C: 旧实现是 `static std::mutex mutex;` 的函数内静态量；C 里用文件作用域的
//    PTHREAD_MUTEX_INITIALIZER（C_STYLE 第 8 节：永不销毁的静态锁直接初始化）。
//    永远不销毁：本库被 LD_PRELOAD 进访客进程，析构顺序不可控。
static pthread_mutex_t g_patch_mutex = PTHREAD_MUTEX_INITIALIZER;

pthread_mutex_t *box_syscall_patch_mutex(void) {
    return &g_patch_mutex;
}

// C: RAII 的 PatchGuard 改成显式 enter / leave 配对（调用方用 goto done 保证所有
//    出口前都 leave）。leave 后把 mutex 置空，重复 leave 是安全的空操作。
void box_syscall_patch_guard_enter(box_syscall_patch_guard_t *guard) {
    if (guard == NULL) {
        return;
    }
    guard->mutex = box_syscall_patch_mutex();
    pthread_mutex_lock(guard->mutex);
}

void box_syscall_patch_guard_leave(box_syscall_patch_guard_t *guard) {
    if (guard == NULL || guard->mutex == NULL) {
        return;
    }
    pthread_mutex_unlock(guard->mutex);
    guard->mutex = NULL;
}

bool box_syscall_for_each_maps_entry(box_syscall_maps_visitor_t visit, void *context) {
    if (visit == NULL) {
        return false;
    }

    const int fd =
            (int)syscall(SYS_openat, AT_FDCWD, "/proc/self/maps", O_RDONLY | O_CLOEXEC, 0);
    if (fd < 0) {
        LOGE("syscall scan: unable to open /proc/self/maps: errno=%d", errno);
        return false;
    }

    // 线程局部：本函数会被 dlopen 入口回调 / 后台扫描线程调用，调用方栈可能很小。
    // 回调里可能再进本函数，内层返回后外层从 0 重新 append，内层内容被完整覆盖。
    static _Thread_local char line[BOX_SYSCALL_MAPS_LINE_SIZE];
    box_syscall_maps_line_buffer_t buffer;
    buffer.data = line;
    buffer.capacity = sizeof(line);
    buffer.length = 0;
    buffer.truncated = false;

    bool keep_going = true;
    bool read_failed = false;

    // chunk 必须留在栈上：回调里可能再次调用本函数，内层会重写同一份缓冲，
    // 而外层循环正按 cursor 消费它。
    char chunk[4096];
    while (keep_going) {
        const long got = syscall(SYS_read, fd, chunk, sizeof(chunk));
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            read_failed = true;
            break;
        }
        if (got == 0) {
            break;
        }

        const char *cursor = chunk;
        const char *const end = chunk + got;
        while (keep_going) {
            const char *newline =
                    (const char *)memchr(cursor, '\n', (size_t)(end - cursor));
            if (newline == NULL) {
                maps_line_buffer_append(&buffer, cursor, (size_t)(end - cursor));
                break;
            }
            maps_line_buffer_append(&buffer, cursor, (size_t)(newline - cursor));
            keep_going = maps_line_buffer_flush(&buffer, visit, context);
            cursor = newline + 1;
        }
    }

    // maps 正常以换行结束，但不依赖这一点：尾部半行也要处理。
    if (keep_going && buffer.length > 0) {
        maps_line_buffer_flush(&buffer, visit, context);
    }

    // 裸 close 不动 fdsan 用户态属主表，fd 号复用后会让新的属主撞上陈旧 tag 并 abort。
    sys_close(fd);

    if (read_failed) {
        LOGE("syscall scan: unable to read /proc/self/maps: errno=%d", errno);
        return false;
    }
    return true;
}

const char *box_syscall_basename_of(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const char *name = strrchr(path, '/');
    return name == NULL ? path : name + 1;
}

bool box_syscall_path_has_shared_object_suffix(const char *path) {
    if (path == NULL) {
        return false;
    }

    const char *dot = strstr(path, ".so");
    if (dot == NULL) {
        return false;
    }

    const char *cursor = dot + 3;
    if (*cursor == '\0') {
        return true;  // foo.so
    }
    if (*cursor != '.') {
        return false;  // ".so" 只是文件名的一部分
    }

    // foo.so.1 / foo.so.1.2：只接受数字与点。
    for (++cursor; *cursor != '\0'; ++cursor) {
        if ((*cursor < '0' || *cursor > '9') && *cursor != '.') {
            return false;
        }
    }
    return true;
}

bool box_syscall_is_system_library_path(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;
    }

    static const char *const system_prefixes[] = {
        "/apex/",         "/system/",         "/system_ext/",
        "/vendor/",       "/product/",        "/odm/",
        "/oem/",          "/bionic/",         "/data/asan/",
        "/data/nativetest/", "/data/nativetest64/", "/data/local/tmp/",
        "/sbin/",         "/bin/",            "/lib/",
        "/lib64/",        "/usr/lib/",        "/usr/lib64/",
    };
    for (size_t i = 0; i < sizeof(system_prefixes) / sizeof(system_prefixes[0]); ++i) {
        const char *prefix = system_prefixes[i];
        if (strncmp(path, prefix, strlen(prefix)) == 0) {
            return true;
        }
    }
    return false;
}

bool box_syscall_is_app_so_path(const char *path) {
    if (path == NULL || path[0] != '/') {
        return false;  // 解析成绝对路径之后才能判断
    }

    // 线程局部：本函数会被 dlopen 入口回调调用，那里栈可能很小。
    static _Thread_local char normalized[PATH_MAX];
    box_syscall_strip_deleted_suffix(path, normalized, sizeof(normalized));
    if (normalized[0] == '\0') {
        return false;
    }
    if (!box_syscall_path_has_shared_object_suffix(normalized)) {
        return false;
    }
    if (box_syscall_is_system_library_path(normalized)) {
        return false;
    }
    if (is_framework_owned_directory(normalized)) {
        return false;
    }
    if (is_injected_library_name(box_syscall_basename_of(normalized))) {
        return false;
    }
    return true;
}

bool box_syscall_is_worth_scanning(const char *requested_path) {
    if (requested_path == NULL || requested_path[0] == '\0') {
        return false;
    }

    const char *name = box_syscall_basename_of(requested_path);
    if (name == NULL || name[0] == '\0' ||
        !box_syscall_path_has_shared_object_suffix(name)) {
        return false;  // .apk / 资源文件 / 非共享库
    }
    if (is_injected_library_name(name)) {
        return false;
    }
    if (requested_path[0] != '/') {
        return true;  // 裸名交给 linker，真实路径以 maps 为准
    }

    static _Thread_local char normalized[PATH_MAX];
    box_syscall_strip_deleted_suffix(requested_path, normalized, sizeof(normalized));
    if (box_syscall_is_system_library_path(normalized) ||
        is_framework_owned_directory(normalized)) {
        return false;
    }
    return true;
}

bool box_syscall_query_memory_range(uintptr_t address, size_t length,
                                    box_syscall_memory_range_state_t *state) {
    if (state == NULL || length == 0 || address == 0) {
        return false;
    }

    const uintptr_t end = address + length;
    if (end <= address) {
        return false;  // 溢出
    }

    box_syscall_query_range_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.covered = true;
    ctx.all_executable = true;
    ctx.all_readable = true;
    ctx.cursor = address;
    ctx.end = end;

    if (!box_syscall_for_each_maps_entry(visit_query_range_entry, &ctx)) {
        return false;
    }

    memset(state, 0, sizeof(*state));
    state->fully_mapped = ctx.covered && ctx.cursor >= end;
    state->all_executable = state->fully_mapped && ctx.all_executable;
    state->all_readable = state->fully_mapped && ctx.all_readable;
    return true;
}

bool box_syscall_collect_exec_maps_ranges(const char *file_path,
                                         box_syscall_exec_range_list_t *out) {
    if (out == NULL) {
        return false;
    }

    char wanted[PATH_MAX];
    box_syscall_strip_deleted_suffix(file_path, wanted, sizeof(wanted));
    if (wanted[0] == '\0') {
        return true;
    }

    box_syscall_collect_maps_range_context_t ctx;
    ctx.wanted = wanted;
    ctx.out = out;
    return box_syscall_for_each_maps_entry(visit_collect_maps_range, &ctx);
}

void box_syscall_collect_exec_elf_ranges(const char *path, uintptr_t load_bias,
                                        const void *phdr, size_t phnum,
                                        box_syscall_exec_range_list_t *out) {
    if (out == NULL || phdr == NULL || phnum == 0) {
        return;
    }

    if (path == NULL || path[0] != '/') {
        return;
    }

    box_syscall_exec_range_list_t maps_ranges = BOX_SYSCALL_EXEC_RANGE_LIST_INIT;
    if (!box_syscall_collect_exec_maps_ranges(path, &maps_ranges)) {
        // 无法证明内存可读时宁可不扫，也不冒 SIGSEGV 的风险。
        LOGW("syscall scan: /proc/self/maps unavailable; skip scanning %s", path);
        box_syscall_exec_range_list_clear(&maps_ranges);
        return;
    }
    if (maps_ranges.count == 0) {
        box_syscall_exec_range_list_clear(&maps_ranges);
        return;
    }

    const ElfW(Phdr) *headers = (const ElfW(Phdr) *)phdr;
    for (size_t i = 0; i < phnum; ++i) {
        const ElfW(Phdr) *p = &headers[i];
        if (p->p_type != PT_LOAD || (p->p_flags & PF_X) == 0 || p->p_memsz == 0) {
            continue;
        }

        const uint64_t vaddr = (uint64_t)p->p_vaddr;
        const uint64_t memsz = (uint64_t)p->p_memsz;
        if (vaddr > UINTPTR_MAX - load_bias ||
            memsz > UINTPTR_MAX - (load_bias + (uintptr_t)vaddr)) {
            // 回绕后的区间会指向任意地址，宁可漏扫。
            LOGW("syscall scan: %s has a wrapped PT_LOAD segment; skip", path);
            continue;
        }

        const uintptr_t elf_start = load_bias + (uintptr_t)vaddr;
        const uintptr_t elf_end = elf_start + (uintptr_t)memsz;
        for (size_t m = 0; m < maps_ranges.count; ++m) {
            const box_syscall_exec_range_t *mapping = &maps_ranges.items[m];
            if (!ranges_overlap(elf_start, elf_end, mapping->start, mapping->end)) {
                continue;
            }
            const uintptr_t start =
                    elf_start > mapping->start ? elf_start : mapping->start;
            const uintptr_t end = elf_end < mapping->end ? elf_end : mapping->end;
            if (start < end) {
                box_syscall_exec_range_list_push(out, start, end);
            }
        }
    }

    box_syscall_exec_range_list_clear(&maps_ranges);
}

bool box_syscall_collect_loaded_library_ranges(const char *path,
                                              box_syscall_exec_range_list_t *out) {
    if (out == NULL) {
        return false;
    }
    box_syscall_exec_range_list_clear(out);

    char wanted[PATH_MAX];
    box_syscall_strip_deleted_suffix(path, wanted, sizeof(wanted));
    if (wanted[0] == '\0') {
        return false;
    }

    box_syscall_library_match_t match;
    memset(&match, 0, sizeof(match));
    if (find_library_match(path, &match, true)) {
        box_syscall_collect_exec_elf_ranges(wanted, match.bias, match.phdr, match.phnum, out);
    }

    if (out->count == 0) {
        // linker 报告的路径可能与我们解析的完全不同（namespace / symlink）：
        // maps 的 r+x 映射本身就是安全可读的可执行内存，直接扫它。
        if (!box_syscall_collect_exec_maps_ranges(wanted, out)) {
            return false;
        }
    }
    return out->count != 0;
}

bool box_syscall_is_library_linked(const char *path) {
    // 轮询路径：不打日志、不解析段。
    return find_library_match(path, NULL, false);
}

bool box_syscall_collect_main_executable_ranges(char *path_out, size_t path_capacity,
                                               box_syscall_exec_range_list_t *out) {
    if (out == NULL) {
        return false;
    }

    box_syscall_main_lookup_t lookup;
    memset(&lookup, 0, sizeof(lookup));
    dl_iterate_phdr(main_phdr_callback, &lookup);
    if (!lookup.found) {
        LOGW("syscall scan: main executable is not in dl_iterate_phdr");
        return false;
    }

    // bias != 0：PIE 主程序，load bias 落在 offset 0 的映射里，可反查路径。
    // bias == 0：非 PIE，地址 0 没法反查，退回 /proc/self/exe。
    char executable[PATH_MAX] = {0};
    if (lookup.bias != 0) {
        box_syscall_resolve_path_context_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.address = lookup.bias;
        ctx.out = executable;
        ctx.size = sizeof(executable);
        box_syscall_for_each_maps_entry(visit_containing_entry, &ctx);
    }
    if (executable[0] == '\0') {
        read_self_exe(executable, sizeof(executable));
    }

    // 系统进程（app_process / linker64）的 main executable 不属于「直接启动的
    // 应用 ELF」。用 linker64 加载 PROGRAM 时第一项仍是 linker64，只能跳过。
    if (executable[0] == '\0' || box_syscall_is_system_library_path(executable)) {
        return false;
    }

    box_syscall_collect_exec_elf_ranges(executable, lookup.bias, lookup.phdr, lookup.phnum, out);
    if (path_out != NULL && path_capacity > 0) {
        // C: 旧实现是 `*path = executable`（std::string，必然容得下）；C 里调用方给
        //    容量，超长按截断处理而不是留空，保证返回值与 path 一致。
        const size_t length = strnlen(executable, path_capacity - 1);
        memcpy(path_out, executable, length);
        path_out[length] = '\0';
    }
    return true;
}

size_t box_syscall_read_self_memory(uintptr_t address, void *out, size_t size) {
    if (out == NULL || size == 0 || address == 0) {
        return 0;
    }

    struct iovec local;
    struct iovec remote;
    local.iov_base = out;
    local.iov_len = size;
    remote.iov_base = (void *)address;
    remote.iov_len = size;

    // raw syscall：crc 模块 hook 了 libc 的 process_vm_readv 并在 pid == self
    // 时返回自己的数据，走 libc 会读到被替换的字节。
    const long copied =
            syscall(__NR_process_vm_readv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    if (copied <= 0) {
        return 0;
    }
    return (size_t)copied > size ? size : (size_t)copied;
}

size_t box_syscall_page_size_bytes(void) {
    pthread_once(&g_page_size_once, page_size_init);
    return g_page_size_cached;
}

bool box_syscall_is_syscall_instruction(uintptr_t address) {
    uint32_t insn = 0;
    return box_syscall_read_self_memory(address, &insn, sizeof(insn)) == sizeof(insn) &&
           insn == 0xD4000001u;
}

bool box_syscall_prepare_code_page_for_patch(uintptr_t address) {
    const size_t page = box_syscall_page_size_bytes();
    const uintptr_t page_base = address & ~(uintptr_t)(page - 1);
    const uintptr_t page_end = page_base + page;
    if (page_end <= page_base) {
        return false;
    }

    box_syscall_page_protection_context_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.page_base = page_base;
    ctx.page_end = page_end;
    box_syscall_for_each_maps_entry(visit_prepare_page, &ctx);
    if (!ctx.patchable || ctx.protection == 0) {
        return false;
    }

    // 预演 Dobby 的页操作：加得上写权限、还能恢复原权限，才交给它。
    // 用 raw syscall，避免绕回本模块自己的 mprotect hook。
    if (syscall(__NR_mprotect, page_base, page, ctx.protection | PROT_WRITE) != 0) {
        return false;
    }
    if (syscall(__NR_mprotect, page_base, page, ctx.protection) != 0) {
        // 恢复失败比不装更糟：页面会留在可写可执行状态。
        LOGE("syscall scan: failed to restore protection at %p: errno=%d", (void *)page_base,
             errno);
        return false;
    }
    return true;
}

size_t box_syscall_capture_code_pages(uintptr_t address, size_t length,
                                     box_syscall_code_page_protection_t *out, size_t capacity) {
    if (address == 0 || length == 0 || out == NULL || capacity == 0) {
        return 0;
    }

    const size_t page = box_syscall_page_size_bytes();
    if (page == 0 || (page & (page - 1)) != 0) {
        return 0;
    }

    const uintptr_t first_page = address & ~(uintptr_t)(page - 1);
    const uintptr_t last_offset = length - 1;
    if (address > UINTPTR_MAX - last_offset) {
        return 0;
    }
    const uintptr_t last_page = (address + last_offset) & ~(uintptr_t)(page - 1);

    size_t captured = 0;
    for (uintptr_t current = first_page; captured < capacity; current += page) {
        // 单页权限查询：页完整落在一个映射里才记录。
        box_syscall_page_protection_context_t ctx;
        memset(&ctx, 0, sizeof(ctx));
        ctx.page_base = current;
        ctx.page_end = current + page;
        box_syscall_for_each_maps_entry(visit_single_page, &ctx);
        if (ctx.found && ctx.protection != 0) {
            out[captured].page = current;
            out[captured].protection = ctx.protection;
            ++captured;
        }
        if (current >= last_page) {
            break;
        }
    }
    return captured;
}

void box_syscall_restore_code_pages(const box_syscall_code_page_protection_t *pages,
                                   size_t count) {
    if (pages == NULL) {
        return;
    }
    const size_t page = box_syscall_page_size_bytes();
    for (size_t i = 0; i < count; ++i) {
        // 原本就不可写的页（普通代码段）：Dobby 留下的 r-x 正是原样。
        if ((pages[i].protection & PROT_WRITE) == 0) {
            continue;
        }
        if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0) {
            LOGE("syscall scan: failed to restore write permission at %p: errno=%d",
                 (void *)pages[i].page, errno);
        }
    }
}

void box_syscall_restore_code_pages_strict(const box_syscall_code_page_protection_t *pages,
                                          size_t count) {
    if (pages == NULL) {
        return;
    }
    const size_t page = box_syscall_page_size_bytes();
    for (size_t i = 0; i < count; ++i) {
        if (syscall(__NR_mprotect, pages[i].page, page, pages[i].protection) != 0) {
            LOGE("syscall scan: failed to restore protection at %p: errno=%d",
                 (void *)pages[i].page, errno);
        }
    }
}

int box_syscall_scan_memory_range(const char *source, uintptr_t start, uintptr_t end,
                                  box_syscall_site_visitor_t visitor, bool *aborted,
                                  bool require_executable) {
    if (aborted != NULL) {
        *aborted = false;
    }
    if (start >= end || visitor == NULL) {
        return 0;
    }

    const char *origin = source != NULL ? source : "?";

    // fail-closed：证明不了「整段可读（且要求时可执行）」就一个站点都不扫。
    box_syscall_memory_range_state_t state;
    memset(&state, 0, sizeof(state));
    if (!box_syscall_query_memory_range(start, end - start, &state) || !state.fully_mapped ||
        !state.all_readable || (require_executable && !state.all_executable)) {
        LOGW("syscall scan: skip [%p, %p) from %s (mapped=%d readable=%d executable=%d)",
             (void *)start, (void *)end, origin, (int)state.fully_mapped,
             (int)state.all_readable, (int)state.all_executable);
        return 0;
    }

    uintptr_t cursor = start;
    if ((cursor & 3u) != 0) {
        if (cursor > UINTPTR_MAX - 3u) {
            return 0;
        }
        cursor = (cursor + 3u) & ~(uintptr_t)3u;
    }
    if (cursor >= end) {
        return 0;
    }

    // 线程局部的指令缓冲：热路径不重复分配，读取也不会因为目标页消失而崩。
    //
    // C: 旧实现是 `static thread_local std::vector<uint32_t> staging;`（线程退出时
    //    析构）。C 里改成线程局部的裸指针，首次使用时 malloc 一次、之后不再释放 ——
    //    与本库「永不析构」的整体约定一致（同 preload.c 的注释）。
    static _Thread_local uint32_t *staging = NULL;
    if (staging == NULL) {
        staging = (uint32_t *)malloc(BOX_SYSCALL_STAGING_WORDS * sizeof(uint32_t));
        if (staging == NULL) {
            return 0;
        }
    }

    box_syscall_scan_context_t context;
    context.visitor = visitor;
    context.count = 0;
    context.aborted = false;

    while (cursor < end) {
        const uintptr_t behind = (cursor - start >= BOX_SYSCALL_SCAN_LOOK_BEHIND)
                                         ? cursor - BOX_SYSCALL_SCAN_LOOK_BEHIND
                                         : cursor;
        const uintptr_t hi = (end - cursor <= BOX_SYSCALL_SCAN_CHUNK) ? end
                                                                     : cursor + BOX_SYSCALL_SCAN_CHUNK;
        const size_t want = (size_t)(hi - behind);

        const size_t copied = box_syscall_read_self_memory(behind, staging, want);
        if (copied >= sizeof(uint32_t)) {
            const uintptr_t readable_end = behind + copied;
            const uintptr_t scan_end = hi < readable_end ? hi : readable_end;
            const size_t first = (size_t)((cursor - behind) / sizeof(uint32_t));
            const size_t limit = (size_t)((scan_end - behind) / sizeof(uint32_t));
            if (limit > first) {
                box_syscall_code_buffer_t buffer;
                buffer.insns = staging;
                buffer.count = copied / sizeof(uint32_t);
                buffer.base = behind;
                box_syscall_search_buffer(&buffer, first, limit, origin, scan_callback, &context);
                if (context.aborted) {
                    break;
                }
            }
        }
        // 整块读不到（已被 unmap）：跳过继续，不当作失败。
        cursor = hi;
    }

    if (aborted != NULL) {
        *aborted = context.aborted;
    }
    return context.count;
}

int box_syscall_scan_exec_ranges(const char *source,
                                 const box_syscall_exec_range_list_t *ranges,
                                 box_syscall_site_visitor_t visitor) {
    if (visitor == NULL || ranges == NULL) {
        return 0;
    }
    return scan_ranges(source, ranges, visitor);
}

int box_syscall_scan_loaded_library(const char *requested_path,
                                   box_syscall_site_visitor_t visitor) {
    if (visitor == NULL || !box_syscall_is_worth_scanning(requested_path)) {
        return 0;
    }

    const char *requested_name = box_syscall_basename_of(requested_path);
    if (requested_name == NULL || requested_name[0] == '\0') {
        return 0;
    }

    // dlopen 的入参可能是相对路径 / 软链接，真实映射路径以 maps 为准。
    box_syscall_str_list_t candidates = {NULL, 0, 0};
    box_syscall_candidate_context_t ctx;
    ctx.requested_name = requested_name;
    ctx.candidates = &candidates;
    box_syscall_for_each_maps_entry(visit_candidate_entry, &ctx);

    if (candidates.count == 0 && requested_path[0] == '/' &&
        box_syscall_is_app_so_path(requested_path)) {
        char stripped[PATH_MAX];
        box_syscall_strip_deleted_suffix(requested_path, stripped, sizeof(stripped));
        str_list_push(&candidates, stripped);
    }

    if (candidates.count == 0) {
        LOGW("syscall scan: request %s: no matching application SO in /proc/self/maps "
             "(basename mismatch, already unloaded, or filtered as a system/framework path)",
             requested_path);
        str_list_free(&candidates);
        return 0;
    }

    int scanned = 0;
    for (size_t i = 0; i < candidates.count; ++i) {
        const char *path = candidates.items[i];
        if (!claim_scan_target(path)) {
            continue;
        }

        bool found = false;
        scan_library_exec_ranges(path, visitor, &found);
        if (!found) {
            // 还没进 dl_iterate_phdr / 还看不到执行映射：释放标记，下次重试。
            release_scan_target(path);
            continue;
        }
        ++scanned;
    }
    str_list_free(&candidates);
    return scanned;
}

int box_syscall_scan_main_executable(box_syscall_site_visitor_t visitor) {
    if (visitor == NULL) {
        return 0;
    }

    char path[PATH_MAX] = {0};
    box_syscall_exec_range_list_t ranges = BOX_SYSCALL_EXEC_RANGE_LIST_INIT;
    if (!box_syscall_collect_main_executable_ranges(path, sizeof(path), &ranges)) {
        box_syscall_exec_range_list_clear(&ranges);
        return 0;
    }

    const int scanned = scan_ranges(path, &ranges, visitor);
    box_syscall_exec_range_list_clear(&ranges);
    return scanned;
}

bool box_syscall_is_android_java_process(void) {
    box_syscall_java_process_context_t ctx;
    ctx.found = false;
    box_syscall_for_each_maps_entry(visit_java_process_entry, &ctx);
    return ctx.found;
}

int box_syscall_record_virtual_application_libraries(box_syscall_site_visitor_t visitor) {
    if (visitor == NULL) {
        return 0;
    }

    box_syscall_str_list_t libraries = {NULL, 0, 0};
    box_syscall_library_collect_context_t ctx;
    ctx.libraries = &libraries;
    box_syscall_for_each_maps_entry(visit_library_entry, &ctx);

    int scanned = 0;
    for (size_t i = 0; i < libraries.count; ++i) {
        const char *path = libraries.items[i];
        if (!box_syscall_is_library_linked(path)) {
            continue;
        }
        scanned += box_syscall_scan_loaded_library(path, visitor);
    }
    str_list_free(&libraries);
    return scanned;
}
