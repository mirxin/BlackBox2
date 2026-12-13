#include "common/xdl-bridge.h"

#include <string.h>

#include "common/util.h"
#include "log.h"

// xDL 的统一入口。设计说明见 common/xdl-bridge.h 的注释块。
//
// 这个文件只做四件事，不包含任何业务语义：
//   1. 把 xdl_open / xdl_close 的错误统一成一条 WARN；
//   2. 固定符号查找顺序（先 .dynsym 后 .symtab/.gnu_debugdata）；
//   3. 提供「一次 open + sym + close」的便捷入口；
//   4. 把地址反查 / 遍历包一层，避免调用方直接碰 xdl_* 的 flags 细节。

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
    return xdl_addr(address, info, &cache) != 0;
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
