#include "common/xdl-bridge.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include "common/util.h"
#include "log.h"

// xDL 的统一入口。设计说明见 common/xdl-bridge.h 的注释块。
//
// 这个文件只做五件事，不包含任何业务语义：
//   1. 把 xdl_open / xdl_close 的错误统一成一条 WARN；
//   2. 固定符号查找顺序（先 .dynsym 后 .symtab/.gnu_debugdata）；
//   3. 提供「一次 open + sym + close」的便捷入口；
//   4. 把地址反查 / 遍历包一层，避免调用方直接碰 xdl_* 的 flags 细节；
//   5. 收口「系统库集合」与「linker 私有符号」两种最常被问到的查找。

// ---------------------------------------------------------------------------
// 句柄
// ---------------------------------------------------------------------------

void *box_xdl_open(const char *lib_name, int flags) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        LOGE("xdl: open called without a library name");
        return NULL;
    }

    // xDL 对已加载的库是「解析内存里的 ELF」，不会触发 dlopen，所以这里不需要
    // 额外的「是否已加载」判断：找不到就是真的找不到。
    void *handle = xdl_open(lib_name, flags);
    if (handle == NULL) {
        // 这条日志是排查「库不在这个进程里」的唯一线索，必须带库名。
        LOGW("xdl: unable to open %s", lib_name);
    }
    return handle;
}

void *box_xdl_close(void *handle) {
    if (handle == NULL) {
        return NULL;
    }
    // xdl_close 返回的是内部持有的 **linker handle**（用 XDL_TRY_FORCE_LOAD /
    // XDL_ALWAYS_FORCE_LOAD 时才有意义，对应一次真正的 dlopen 引用），不是 NULL。
    // 本层默认用 XDL_DEFAULT，拿到的必然是 NULL；但仍然原样透传，免得将来有人
    // 用 FORCE_LOAD 打开后把引用计数漏掉。
    return xdl_close(handle);
}

// ---------------------------------------------------------------------------
// 进程级句柄缓存
// ---------------------------------------------------------------------------

// 会被反复打开的库。表是静态的：初始化阶段这些名字要问上百次，而 xdl_open 每次都要
// 遍历 linker 的表，缓存一次就够。
//
//   libc.so / libdl.so —— 系统库集合。API 24 起 dlopen / dlsym / dl_iterate_phdr
//   由 libc.so 导出（bionic 把它们并进了 libc），24 之前住在 libdl.so，所以两个都要试。
//
//   linker64 / linker / ld-android.so —— linker 私有符号的来源，同样只是名字不同
//   的同一映像（32 位是 linker，64 位是 linker64，文件真名 ld-android.so）。
#define BOX_XDL_SYSTEM_LIBRARY_COUNT 5

static const char *const g_system_libraries[BOX_XDL_SYSTEM_LIBRARY_COUNT] = {
        "libc.so",
        "libdl.so",
        "linker64",
        "linker",
        "ld-android.so",
};

// box_xdl_system_sym 只扫前两个（系统库），box_xdl_linker_sym 只扫后三个。
#define BOX_XDL_SYSTEM_LIBRARY_LIMIT 2

// 每个库槽位三个状态：未尝试 / 已拿到句柄 / 确认拿不到。
// 用原子量发布而不是加锁：初始化阶段多个模块会并发地问同一批符号。
#define BOX_XDL_HANDLE_UNSET 0
#define BOX_XDL_HANDLE_READY 1
#define BOX_XDL_HANDLE_MISSING 2

typedef struct box_xdl_handle_slot {
    _Atomic(void *) handle;
    _Atomic int state;
} box_xdl_handle_slot_t;

static box_xdl_handle_slot_t g_handle_slots[BOX_XDL_SYSTEM_LIBRARY_COUNT];
static pthread_mutex_t g_handle_mutex = PTHREAD_MUTEX_INITIALIZER;

static int system_library_index(const char *lib_name) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        return 0;  // 默认 libc.so
    }
    for (int i = 0; i < BOX_XDL_SYSTEM_LIBRARY_COUNT; ++i) {
        if (strcmp(lib_name, g_system_libraries[i]) == 0) {
            return i;
        }
    }
    return -1;
}

bool box_xdl_is_system_library(const char *lib_name) {
    return system_library_index(lib_name) >= 0;
}

void *box_xdl_system_handle(const char *lib_name) {
    const int index = system_library_index(lib_name);
    if (index < 0) {
        // 不在系统库集合里就走「不缓存」的路径，免得把任意库名塞进这张小表。
        return box_xdl_open(lib_name, XDL_DEFAULT);
    }

    box_xdl_handle_slot_t *slot = &g_handle_slots[index];
    const int state = atomic_load_explicit(&slot->state, memory_order_acquire);
    if (state == BOX_XDL_HANDLE_READY) {
        return atomic_load_explicit(&slot->handle, memory_order_acquire);
    }
    if (state == BOX_XDL_HANDLE_MISSING) {
        return NULL;
    }

    pthread_mutex_lock(&g_handle_mutex);
    void *handle = NULL;
    if (atomic_load_explicit(&slot->state, memory_order_relaxed) == BOX_XDL_HANDLE_UNSET) {
        // 静默打开：这一步在初始化阶段会反复失败（例如没有 libdl.so 的进程），
        // 每次都打 WARN 会淹掉真正的告警。
        handle = xdl_open(g_system_libraries[index], XDL_DEFAULT);
        atomic_store_explicit(&slot->handle, handle, memory_order_release);
        atomic_store_explicit(&slot->state,
                              handle != NULL ? BOX_XDL_HANDLE_READY : BOX_XDL_HANDLE_MISSING,
                              memory_order_release);
    } else {
        handle = atomic_load_explicit(&slot->handle, memory_order_acquire);
    }
    pthread_mutex_unlock(&g_handle_mutex);
    return handle;
}

// 探测：只回答「能不能」，不保留任何状态。已加载时连 force 都不用走，省一次 linker
// 内部的 soinfo 扫描。
bool box_xdl_probe_loadable(const char *lib_name) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        return false;
    }

    void *handle = xdl_open(lib_name, XDL_DEFAULT);
    if (handle != NULL) {
        xdl_close(handle);
        return true;
    }

    // 未加载：XDL_TRY_FORCE_LOAD 会找到 linker 的 do_dlopen 并用系统库的 caller addr
    // 去调，绕过调用者的命名空间限制。xdl_close 返回的 linker handle 只对
    // XDL_ALWAYS_FORCE_LOAD 有意义，这里原样丢掉即可（引用计数由 linker 自己维持
    // 到进程结束，探测库不会被真正卸载）。
    handle = xdl_open(lib_name, XDL_TRY_FORCE_LOAD);
    if (handle == NULL) {
        return false;
    }
    xdl_close(handle);
    return true;
}

// ---------------------------------------------------------------------------
// 符号查找
// ---------------------------------------------------------------------------

void *box_xdl_sym_export(void *handle, const char *symbol, size_t *symbol_size) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    // xdl_sym 只查 .dynsym（等价 dlsym，但不受命名空间限制）。
    return xdl_sym(handle, symbol, symbol_size);
}

void *box_xdl_sym_hidden(void *handle, const char *symbol, size_t *symbol_size) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    // xdl_dsym 查 .symtab 以及 .gnu_debugdata 里的 .symtab —— hidden visibility 的
    // C++ 内部符号只在这里。代价是读文件、必要时解 xz，所以放在 dlsym 之后。
    return xdl_dsym(handle, symbol, symbol_size);
}

void *box_xdl_sym(void *handle, const char *symbol, size_t *symbol_size) {
    if (handle == NULL || symbol == NULL) {
        return NULL;
    }
    // 顺序固定：先便宜且最常见的导出符号，再退到 hidden 符号表。
    // 反过来会让每次查询都去读文件 / 解 xz。
    void *address = box_xdl_sym_export(handle, symbol, symbol_size);
    if (address != NULL) {
        return address;
    }
    return box_xdl_sym_hidden(handle, symbol, symbol_size);
}

void *box_xdl_system_sym(const char *symbol, size_t *symbol_size) {
    if (symbol == NULL || symbol[0] == '\0') {
        return NULL;
    }
    if (symbol_size != NULL) {
        *symbol_size = 0;
    }

    // 只查 .dynsym：这三个库需要控住的符号（dlopen / mprotect / 属性读取）都是
    // 导出符号，退到 .symtab 只会白读一次磁盘。
    for (int i = 0; i < BOX_XDL_SYSTEM_LIBRARY_LIMIT; ++i) {
        void *handle = box_xdl_system_handle(g_system_libraries[i]);
        if (handle == NULL) {
            continue;
        }
        void *address = box_xdl_sym_export(handle, symbol, symbol_size);
        if (address != NULL) {
            return address;
        }
    }
    return NULL;
}

void *box_xdl_linker_sym(const char *symbol, size_t *symbol_size) {
    if (symbol == NULL || symbol[0] == '\0') {
        return NULL;
    }
    if (symbol_size != NULL) {
        *symbol_size = 0;
    }

    // linker 的符号两种都有：__loader_dlopen 这类导出，__dl__ZL10g_dl_mutex 这类
    // C++ 内部符号只在 .symtab。所以这里用 box_xdl_sym 的「先导出后 hidden」顺序。
    for (int i = BOX_XDL_SYSTEM_LIBRARY_LIMIT; i < BOX_XDL_SYSTEM_LIBRARY_COUNT; ++i) {
        void *handle = box_xdl_system_handle(g_system_libraries[i]);
        if (handle == NULL) {
            continue;
        }
        void *address = box_xdl_sym(handle, symbol, symbol_size);
        if (address != NULL) {
            return address;
        }
    }
    return NULL;
}

// ---------------------------------------------------------------------------
// 便捷函数
// ---------------------------------------------------------------------------

// 三种查找共用的骨架：open -> 查 -> close。finder 决定查哪张表。
static void *lookup_once(const char *lib_name, const char *symbol, size_t *symbol_size,
                         void *(*finder)(void *, const char *, size_t *)) {
    if (lib_name == NULL || lib_name[0] == '\0' || symbol == NULL || symbol[0] == '\0') {
        LOGE("xdl: lookup called without library name or symbol");
        return NULL;
    }

    void *handle = box_xdl_open(lib_name, XDL_DEFAULT);
    if (handle == NULL) {
        // box_xdl_open 已经打过 WARN，这里不重复。
        return NULL;
    }

    void *address = finder(handle, symbol, symbol_size);
    box_xdl_close(handle);

    if (address == NULL) {
        // 库在、符号不在：几乎总是版本不匹配或符号名写错，属于要人看的问题。
        LOGW("xdl: symbol %s not found in %s", symbol, lib_name);
    }
    return address;
}

void *box_xdl_lookup(const char *lib_name, const char *symbol, size_t *symbol_size) {
    return lookup_once(lib_name, symbol, symbol_size, box_xdl_sym);
}

void *box_xdl_lookup_export(const char *lib_name, const char *symbol, size_t *symbol_size) {
    return lookup_once(lib_name, symbol, symbol_size, box_xdl_sym_export);
}

void *box_xdl_lookup_hidden(const char *lib_name, const char *symbol, size_t *symbol_size) {
    return lookup_once(lib_name, symbol, symbol_size, box_xdl_sym_hidden);
}

// ---------------------------------------------------------------------------
// 反查与遍历
// ---------------------------------------------------------------------------

// xdl_addr 的 cache 是**无锁链表**（`handle->next = *cache; *cache = handle;`），
// 并发反查两个不同 so 时两个线程会同时写表头 —— 链表被写坏、句柄泄漏，最后是段错误。
// 反查现在用在安装路径上（hide 的 phdr 过滤、hook 的符号边界判定），必须串行化。
//
// 用**静态初始化**的互斥锁，不用 pthread_once：本库会被 LD_PRELOAD 进会 fork 的访客
// 进程，fork 恰好落在 pthread_once 的 in-progress 窗口里时，子进程会永久卡住（与
// preload.c 里「幂等不用 pthread_once」是同一个理由）。
//
// 不需要递归：唯一的反查重入源（phdr_hider 的 dl_iterate_phdr 过滤器里调反查）已经
// 换成纯地址区间比较，不会再回到本函数。
static pthread_mutex_t g_addr_mutex = PTHREAD_MUTEX_INITIALIZER;

bool box_xdl_address_info(void *address, xdl_info_t *info) {
    if (address == NULL || info == NULL) {
        return false;
    }
    // xdl_addr 的第三个参数是「缓存句柄链」的地址，**不能传 NULL**：它内部会
    // 解引用并往里挂新句柄（xdl.c: `*(xdl_t **)cache = handle`）。
    // 这里用一个进程级静态缓存，既满足它的要求，又让重复反查同一个 so 免于重新解析。
    //
    // 缓存里的句柄由 xDL 自己持有（xdl_open_by_addr 的产物），本层不负责释放：
    // 反查的目标是「已加载的 so」，它们活到进程退出，缓存也就没有释放时机。
    // 用局部静态变量而不是全局，是为了让这份状态只属于本函数。
    static void *cache = NULL;

    pthread_mutex_lock(&g_addr_mutex);
    const bool found = xdl_addr(address, info, &cache) != 0;
    pthread_mutex_unlock(&g_addr_mutex);
    return found;
}

bool box_xdl_library_info(void *handle, const char **path, uintptr_t *load_bias,
                          const void **phdr, size_t *phnum) {
    if (handle == NULL) {
        return false;
    }
    // xdl_info(...XDL_DI_DLINFO...) 只填 fname / fbase / phdr / phnum，不查符号表，
    // 所以这一步是纯内存读，没有磁盘代价。
    xdl_info_t info;
    memset(&info, 0, sizeof(info));
    if (xdl_info(handle, XDL_DI_DLINFO, &info) != 0 || info.dli_fname == NULL) {
        return false;
    }
    if (path != NULL) {
        *path = info.dli_fname;
    }
    if (load_bias != NULL) {
        *load_bias = (uintptr_t)info.dli_fbase;
    }
    if (phdr != NULL) {
        *phdr = (const void *)info.dlpi_phdr;
    }
    if (phnum != NULL) {
        *phnum = info.dlpi_phnum;
    }
    return true;
}

int box_xdl_iterate(int (*callback)(struct dl_phdr_info *info, size_t size, void *data),
                    void *data, int flags) {
    if (callback == NULL) {
        return 0;
    }
    return xdl_iterate_phdr(callback, data, flags);
}

// xdl_iterate_phdr 的回调上下文：找名字等于 target 的那一个。
typedef struct {
    const char *target;
    bool found;
} loaded_query_t;

static int is_loaded_callback(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    loaded_query_t *query = (loaded_query_t *)data;
    if (info == NULL || info->dlpi_name == NULL) {
        return 0;
    }
    // 用 XDL_FULL_PATHNAME 遍历时 dlpi_name 是绝对路径，所以按 basename 比较。
    const char *name = box_util_base_name(info->dlpi_name);
    if (name == NULL || strcmp(name, query->target) != 0) {
        return 0;
    }
    query->found = true;
    return 1;  // 提前停止
}

bool box_xdl_is_loaded(const char *lib_name) {
    if (lib_name == NULL || lib_name[0] == '\0') {
        return false;
    }
    // 传入的可能是绝对路径，统一取 basename 比较。
    const char *target = box_util_base_name(lib_name);
    if (target == NULL) {
        return false;
    }

    loaded_query_t query;
    query.target = target;
    query.found = false;
    // XDL_FULL_PATHNAME：默认模式下系统库的 dlpi_name 常常是空串（只有主可执行
    // 镜像），拿不到文件名就无法比较。
    box_xdl_iterate(is_loaded_callback, &query, XDL_FULL_PATHNAME);
    return query.found;
}

// ---------------------------------------------------------------------------
// 主可执行映像
// ---------------------------------------------------------------------------

// xDL 的 iterate 会主动丢掉「dlpi_name 为空」的条目（xdl_iterate_by_linker_cb 里
// `'\0' == info->dlpi_name[0]` 那条 return），而主可执行映像正好是这一条：bionic 的
// do_dl_iterate_phdr 给 main executable 的 l_name 就是空串（linker_linker.cpp）。
//
// 所以这里是全仓库唯一不用 xDL 的枚举点：调用过一次 linker 自己的 dl_iterate_phdr，
// 只为了拿到这一条。不能改成 map 解析 —— 调用方（syscall_scan）在 preload 阶段还要
// 区分「PIE 主程序（bias != 0，可反查路径）」与「非 PIE（bias == 0，只能读
// /proc/self/exe）」，而这个区别只有 phdr 知道。
typedef struct box_xdl_main_lookup {
    void *phdr;
    size_t phnum;
    uintptr_t load_bias;
    bool found;
} box_xdl_main_lookup_t;

static int main_executable_callback(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    box_xdl_main_lookup_t *lookup = (box_xdl_main_lookup_t *)data;
    if (info == NULL || lookup == NULL) {
        return 1;
    }
    // 主程序是 dl_iterate_phdr 的第一条，且 dlpi_name 为空。
    if (info->dlpi_name != NULL && info->dlpi_name[0] != '\0') {
        return 0;
    }
    lookup->phdr = (void *)info->dlpi_phdr;
    lookup->phnum = (size_t)info->dlpi_phnum;
    lookup->load_bias = (uintptr_t)info->dlpi_addr;
    lookup->found = true;
    return 1;  // 提前停止
}

bool box_xdl_main_executable(void **phdr, size_t *phnum, uintptr_t *load_bias) {
    box_xdl_main_lookup_t lookup;
    memset(&lookup, 0, sizeof(lookup));
    dl_iterate_phdr(main_executable_callback, &lookup);
    if (!lookup.found) {
        return false;
    }
    if (phdr != NULL) {
        *phdr = lookup.phdr;
    }
    if (phnum != NULL) {
        *phnum = lookup.phnum;
    }
    if (load_bias != NULL) {
        *load_bias = lookup.load_bias;
    }
    return true;
}
