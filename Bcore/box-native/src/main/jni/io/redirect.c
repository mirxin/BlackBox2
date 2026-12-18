#include "io/io.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "common/util.h"

// 每线程的路径槽数量。**不要轻易加大**：这是 `_Thread_local` 定长数组，而 bionic 的
// 静态 TLS 是从线程自己的栈里切出来的（§5.5 的栈预算约束）。每加 1 槽就是每线程多
// PATH_MAX（4KB），加到 16 就是每线程 64KB，小栈线程会被直接顶死。
//
// 真正的嵌套压力不靠加槽解决，而是在下面「占槽之前先短路」：
// PLT 腿在 `BOX_HOOK_PLT_SCOPE_ALL` 下把 libc 自己 GOT 里的槽也改了，libc 内部实现
// 会再次回到 hooked_*，形成 `stat → libc stat → hooked_stat → libc stat → …` 的多层
// 串联。这些重入帧拿到的都是上一层已经映射好的虚拟路径，一进来就命中短路、**一槽都
// 不占**，所以 8 槽覆盖的是真正并行的深嵌套，而不是这条自激链。
#define BOX_IO_PATH_SLOTS 8

// 重定向配置 + 已发布快照。
//
// C: 旧的 `std::mutex` → `pthread_mutex_t`；三个 `std::string` → `box_buf_t`（内容仍是
//    任意长度字节串，分配语义与 std::string 一致）；`std::atomic<const Snapshot*>` →
//    `_Atomic(const box_io_redirect_snapshot_t *)`，读写顺序保持 release / acquire。
static pthread_mutex_t g_config_mutex = PTHREAD_MUTEX_INITIALIZER;
static int g_config_user_id = 0;
static int g_config_vpid = -1;
static box_buf_t g_config_internal = BOX_BUF_INIT;
static box_buf_t g_config_external = BOX_BUF_INIT;
static box_buf_t g_config_host = BOX_BUF_INIT;
static _Atomic(const box_io_redirect_snapshot_t *) g_snapshot = NULL;

// 每线程 kPathSlots 个槽循环取用（apply_redirect_buf 占 1 槽，redirect_at_path_buf 占
// 2 槽）。
typedef struct path_arena {
    char slots[BOX_IO_PATH_SLOTS][PATH_MAX];
    size_t next;
} box_io_path_arena_t;

// C: 旧的 thread_local PathArena 换成 _Thread_local（零初始化，next 从 0 开始）。
static _Thread_local box_io_path_arena_t g_path_arena;

static char *acquire_path_slot(void) {
    char *slot = g_path_arena.slots[g_path_arena.next];
    g_path_arena.next = (g_path_arena.next + 1) % BOX_IO_PATH_SLOTS;
    return slot;
}

// C: 旧的 trim_trailing_slashes 返回一份去掉尾部 '/' 的 std::string 副本；这里改成
//    只算长度、不复制也不改原缓冲（配置串保持原样，与旧实现的只读语义一致）。
static void copy_trimmed(char *out, size_t capacity, const box_buf_t *value) {
    size_t length = value->size;
    while (length > 1 && value->data[length - 1] == '/') {
        --length;
    }
    if (length >= capacity) {
        length = capacity - 1;
    }
    if (length != 0) {
        memcpy(out, value->data, length);
    }
    out[length] = '\0';
}

// 每次发布新快照，旧的不释放：vfork 子进程可能还在读。
static void publish_snapshot_locked(void) {
    box_io_redirect_snapshot_t *snapshot =
            (box_io_redirect_snapshot_t *)calloc(1, sizeof(*snapshot));
    if (snapshot == NULL) {
        // C: 旧实现 `new` 失败会抛异常终止；这里只能放弃本次发布，旧快照继续生效。
        return;
    }
    snapshot->user_id = g_config_user_id < 0 ? 0 : g_config_user_id;
    snapshot->vpid = g_config_vpid;
    copy_trimmed(snapshot->internal_prefix, sizeof(snapshot->internal_prefix),
                 &g_config_internal);
    copy_trimmed(snapshot->external_prefix, sizeof(snapshot->external_prefix),
                 &g_config_external);
    copy_trimmed(snapshot->host_package, sizeof(snapshot->host_package), &g_config_host);
    atomic_store_explicit(&g_snapshot, snapshot, memory_order_release);
}

// 命中写 out；未命中返回 NULL（相对路径仍归一成绝对路径）。
static const char *redirect_path(char *out, size_t out_size, const char *path,
                                 const box_io_redirect_snapshot_t *config) {
    if (path == NULL || out == NULL || out_size == 0 || config == NULL) {
        return NULL;
    }
    const char *absolute = path;
    char *resolved = NULL;
    if (path[0] != '/') {
        // resolve 结果只在本调用内有效：用环形槽而不是独立的 _Thread_local 大缓冲，
        // 少占一份每线程的静态 TLS（bionic 的静态 TLS 是从线程栈里切的，见 §5.5）。
        resolved = acquire_path_slot();
        if (!box_io_resolve_at_path_into(AT_FDCWD, path, resolved, PATH_MAX)) {
            return NULL;
        }
        absolute = resolved;
    }

    if (box_io_map_guest_path(absolute, config, out, out_size)) {
        box_util_normalize_path_in_place(out);
        return out;
    }
    if (path[0] == '/') {
        return NULL;
    }
    box_util_normalize_path_in_place(resolved);
    return resolved;
}

// 把 C 字符串写进配置缓冲：等价于旧实现的 `g_config_x = value`。
static void assign_config(box_buf_t *target, const char *value) {
    box_buf_reset(target);
    if (value != NULL) {
        box_buf_append_cstr(target, value);
    }
}

void box_io_set_redirect_user_id(int user_id) {
    pthread_mutex_lock(&g_config_mutex);
    g_config_user_id = user_id < 0 ? 0 : user_id;
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_internal_directory_prefix(const char *prefix) {
    pthread_mutex_lock(&g_config_mutex);
    assign_config(&g_config_internal, prefix);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_external_directory_prefix(const char *prefix) {
    pthread_mutex_lock(&g_config_mutex);
    assign_config(&g_config_external, prefix);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_host_package_name(const char *package) {
    pthread_mutex_lock(&g_config_mutex);
    assign_config(&g_config_host, package);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_set_vpid(int vpid) {
    pthread_mutex_lock(&g_config_mutex);
    g_config_vpid = vpid;
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

const box_io_redirect_snapshot_t *box_io_redirect_snapshot(void) {
    return atomic_load_explicit(&g_snapshot, memory_order_acquire);
}

void box_io_refresh_redirect_snapshot(void) {
    pthread_mutex_lock(&g_config_mutex);
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

void box_io_configure_redirect(const box_io_redirect_config_t *config) {
    if (config == NULL) {
        return;
    }
    // 整组字段在同一次加锁内写入、只发布一个快照：逐个 setter 会让并发进 hook 的
    // 线程看到「internal_prefix 已生效、host_package 还没到」的半成品配置。
    pthread_mutex_lock(&g_config_mutex);
    if (config->user_id >= 0) {
        g_config_user_id = config->user_id;
    }
    if (config->vpid >= 0) {
        g_config_vpid = config->vpid;
    }
    if (config->internal_prefix != NULL && config->internal_prefix[0] != '\0') {
        assign_config(&g_config_internal, config->internal_prefix);
    }
    if (config->external_prefix != NULL && config->external_prefix[0] != '\0') {
        assign_config(&g_config_external, config->external_prefix);
    }
    if (config->host_package != NULL && config->host_package[0] != '\0') {
        assign_config(&g_config_host, config->host_package);
    }
    publish_snapshot_locked();
    pthread_mutex_unlock(&g_config_mutex);
}

const char *box_io_apply_redirect(const char *path, box_buf_t *storage) {
    if (path == NULL || storage == NULL) {
        return path;
    }
    const int saved_errno = errno;
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config == NULL) {
        errno = saved_errno;
        return path;
    }

    // 这里已经不是 vfork 安全路径（storage 自己会 malloc），槽位失败时退回原路径。
    char *mapped = acquire_path_slot();
    const char *result = redirect_path(mapped, PATH_MAX, path, config);
    if (result == NULL || strcmp(result, path) == 0) {
        errno = saved_errno;
        return path;
    }
    // C: 旧的 storage.assign(result) 换成 reset + append；append 失败（OOM）时
    //    必须退回原路径，绝不能把空串交给内核（否则 mount/unlink 之类会打错目标）。
    box_buf_reset(storage);
    if (!box_buf_append_cstr(storage, result)) {
        errno = saved_errno;
        return path;
    }
    const char *text = box_buf_cstr(storage);
    if (text == NULL || text[0] == '\0') {
        errno = saved_errno;
        return path;
    }
    errno = saved_errno;
    return text;
}

const char *box_io_apply_redirect_into(const char *path, char *out, size_t out_size) {
    if (path == NULL || out == NULL || out_size == 0) {
        return path;
    }
    // 路径映射是纯翻译，不该把内部 resolve/proc 读取的 errno 泄漏给调用方。
    const int saved_errno = errno;
    out[0] = '\0';
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config == NULL) {
        errno = saved_errno;
        return path;
    }

    // 短路：路径已经在虚拟根里，映射结果必然是恒等。省掉 redirect_path 里的
    // resolve_absolute（可能读 cwd）+ box_io_map_guest_path 的一串前缀比较。
    //
    // 这不是纯优化 —— PLT 腿在 `BOX_HOOK_PLT_SCOPE_ALL` 下把 libc 自己 GOT 里的槽
    // 也改了，libc 内部实现会再次回到 hooked_*，形成
    // `stat → libc stat → hooked_stat → libc stat → …` 的多层串联；每一层都会拿
    // 到上一层已经映射好的路径，全部命中这个短路。
    if (box_io_path_is_virtual_under(path, config)) {
        errno = saved_errno;
        return path;
    }

    const char *result = redirect_path(out, out_size, path, config);
    if (result == NULL || strcmp(result, path) == 0) {
        out[0] = '\0';
        errno = saved_errno;
        return path;
    }
    const size_t length = strlen(result);
    if (length >= out_size) {
        out[0] = '\0';
        errno = saved_errno;
        return path;
    }
    if (result != out) {
        memmove(out, result, length + 1);
    }
    errno = saved_errno;
    return out;
}

bool box_io_is_virtual_path(const char *path) {
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    return config != NULL && box_io_path_is_virtual_under(path, config);
}

const char *box_io_reverse_redirect_into(const char *path, char *out, size_t out_size) {
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config == NULL) {
        return NULL;
    }
    return box_io_reverse_map_path(path, config, out, out_size);
}

char *box_io_scratch_path_slot(void) {
    return acquire_path_slot();
}

const char *box_io_reverse_redirect_buf(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const int saved_errno = errno;
    const char *result = box_io_reverse_redirect_into(path, acquire_path_slot(), PATH_MAX);
    errno = saved_errno;
    return result;
}

const char *box_io_apply_redirect_buf(const char *path) {
    if (path == NULL) {
        return path;
    }
    const int saved_errno = errno;
    // 先短路再占槽：重入帧（libc 内部再次回到 hooked_*）拿到的已经是虚拟路径，
    // 直接原样返回，不消耗槽位。见 BOX_IO_PATH_SLOTS 的注释。
    const box_io_redirect_snapshot_t *config = box_io_redirect_snapshot();
    if (config != NULL && box_io_path_is_virtual_under(path, config)) {
        errno = saved_errno;
        return path;
    }
    // 每次占新槽：filter 回调里再次进入 open 时外层路径不被覆盖。
    const char *result = box_io_apply_redirect_into(path, acquire_path_slot(), PATH_MAX);
    errno = saved_errno;
    return result;
}

box_io_at_path_view_t box_io_redirect_at_path_buf(int dirfd, const char *pathname) {
    box_io_at_path_view_t at;
    at.dirfd = dirfd;
    at.original = pathname;
    at.mapped = NULL;
    const int saved_errno = errno;
    if (pathname == NULL) {
        return at;
    }

    // 绝对路径且已在虚拟根里：映射是恒等，且 `at.original` 本身就够用
    // （box_io_at_path_view_path 会回退到它）。这条短路对重入帧是常态 ——
    // libc 内部把上一层映射好的虚拟路径再传回来，一进来就命中，一槽都不占。
    if (pathname[0] == '/' && box_io_is_virtual_path(pathname)) {
        return at;
    }

    // full/mapped 必须独立：映射时边读边写，别名会破坏输入。
    char *full = acquire_path_slot();
    char *mapped = acquire_path_slot();

    if (!box_io_resolve_at_path_into(dirfd, pathname, full, PATH_MAX)) {
        errno = saved_errno;
        return at;
    }

    if (box_io_apply_redirect_into(full, mapped, PATH_MAX) == mapped) {
        at.mapped = mapped;
        at.dirfd = AT_FDCWD;
    } else if (full[0] != '\0' && strcmp(full, pathname) != 0) {
        // 未命中映射但 full 是绝对路径：直接下发并归一 dirfd。
        at.mapped = full;
        at.dirfd = AT_FDCWD;
    }
    errno = saved_errno;
    return at;
}

const char *box_io_at_path_view_path(const box_io_at_path_view_t *view) {
    if (view == NULL) {
        return NULL;
    }
    return view->mapped != NULL ? view->mapped : view->original;
}
