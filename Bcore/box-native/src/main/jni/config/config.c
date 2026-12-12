#include "config/config.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "log.h"

// 隐藏名单里存的是短名（无 lib 前缀、无 .so），比全名短得多。
#define BOX_CONFIG_SHORT_NAME 64

// 编译期兜底表（service 未下发时生效）。
static const char *const g_bootstrap_self_libraries[] = {
    "libvmcore.so",  "libvmpreload.so", "libdobby.so",
    "liblsplant.so", "liblzma.so",      "libbytehook.so",
    "libshadowhook.so", "libshadowhook_nothing.so", "liblsplt.so",
};

// 短名：无 lib 前缀、无 .so。
static const char *const g_bootstrap_hidden_libraries[] = {
    "bytehook", "vmcore",   "vmpreload", "lzma",  "dobby",
    "lsplant",  "shadowhook", "shadowhook_nothing", "lsplt",
};

// 四个 hook 库全部列出，不能按当前后端配置裁剪：它们无条件链进 libvmpreload.so 的
// DT_NEEDED，缺一个都会让 LD_PRELOAD 解析失败（访客进程 exit 127）。
static const char *const g_bootstrap_shim_libraries[] = {
    "libvmpreload.so", "libdobby.so",           "libbytehook.so",
    "libshadowhook.so", "libshadowhook_nothing.so", "liblsplt.so",
    "libc++_shared.so",
};

// 框架自有目录（按子串匹配）。这些目录下的 so 是插件 / 虚拟系统镜像 / 访客 shim。
static const char *const g_bootstrap_owned_directories[] = {
    "/virtual/cache/",
    "/virtual/system/",
    "/files/.shim/",
};

// 定长数组：读路径每行 / 每个模块都会走，不能分配。
typedef struct config_snapshot {
    size_t hidden_count;
    char hidden[BOX_CONFIG_MAX_LIBRARIES][BOX_CONFIG_SHORT_NAME];

    size_t self_count;
    char self[BOX_CONFIG_MAX_LIBRARIES][BOX_CONFIG_MAX_LIBRARY_NAME];

    size_t shim_count;
    char shim[BOX_CONFIG_MAX_LIBRARIES][BOX_CONFIG_MAX_LIBRARY_NAME];

    size_t directory_count;
    char directories[BOX_CONFIG_MAX_DIRECTORIES][BOX_CONFIG_MAX_DIRECTORY_LENGTH];
} config_snapshot_t;

// 全部状态用 malloc 出来的对象持有且永不释放：本库会被 LD_PRELOAD 进访客进程，静态
// 析构器在 fork 出来的父子进程里各跑一遍会踩 bionic 的 FORTIFY（同 preload.c 的注释）。
// C: 旧实现用「函数内 static std::mutex* / std::atomic<T>*」达到同样效果；C 里在首次
//    使用时用 pthread_once 初始化一次，语义等价。
static pthread_once_t g_state_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t *g_publish_mutex = NULL;
static _Atomic(box_config_publish_listener_t) g_listener = NULL;
// 当前快照。旧快照永不释放：vfork 出来的子进程可能还在读它。
static _Atomic(config_snapshot_t *) g_snapshot = NULL;

static void config_state_init(void) {
    g_publish_mutex = (pthread_mutex_t *)calloc(1, sizeof(*g_publish_mutex));
    if (g_publish_mutex == NULL) {
        return;
    }
    pthread_mutex_init(g_publish_mutex, NULL);
}

static void config_state_ensure(void) {
    pthread_once(&g_state_once, config_state_init);
}

static void copy_text(char *out, size_t size, const char *source) {
    if (out == NULL || size == 0) {
        return;
    }
    if (source == NULL) {
        out[0] = '\0';
        return;
    }
    size_t length = strlen(source);
    if (length >= size) {
        length = size - 1;
    }
    memcpy(out, source, length);
    out[length] = '\0';
}

static const char *basename_of(const char *path) {
    if (path == NULL) {
        return NULL;
    }
    const char *slash = strrchr(path, '/');
    return slash != NULL ? slash + 1 : path;
}

// "libfoo.so" / "libfoo" / "foo.so" / "foo" → "foo"。带目录时先取 basename。
static void normalize_short(const char *input, char *out, size_t size) {
    const char *name = basename_of(input);
    if (name == NULL) {
        copy_text(out, size, NULL);
        return;
    }
    if (strncmp(name, "lib", 3) == 0) {
        name += 3;
    }
    size_t length = strlen(name);
    if (length > 3 && strcmp(name + length - 3, ".so") == 0) {
        length -= 3;
    }
    if (length >= size) {
        length = size - 1;
    }
    memcpy(out, name, length);
    out[length] = '\0';
}

// basename 与一个短名条目是否等价（四种写法都认）。
static bool short_name_matches(const char *basename, const char *entry) {
    if (basename == NULL || entry == NULL || entry[0] == '\0') {
        return false;
    }
    if (strcmp(basename, entry) == 0) {
        return true;
    }
    const size_t entry_length = strlen(entry);
    // "foo.so"
    if (strncmp(basename, entry, entry_length) == 0 &&
        strcmp(basename + entry_length, ".so") == 0) {
        return true;
    }
    if (strncmp(basename, "lib", 3) != 0) {
        return false;
    }
    const char *stripped = basename + 3;
    // "libfoo"
    if (strcmp(stripped, entry) == 0) {
        return true;
    }
    // "libfoo.so"
    return strncmp(stripped, entry, entry_length) == 0 &&
           strcmp(stripped + entry_length, ".so") == 0;
}

static void fill_bootstrap(config_snapshot_t *snapshot) {
    const size_t hidden_total =
            sizeof(g_bootstrap_hidden_libraries) / sizeof(g_bootstrap_hidden_libraries[0]);
    for (size_t i = 0; i < hidden_total; ++i) {
        if (snapshot->hidden_count >= BOX_CONFIG_MAX_LIBRARIES) {
            break;
        }
        normalize_short(g_bootstrap_hidden_libraries[i],
                        snapshot->hidden[snapshot->hidden_count], BOX_CONFIG_SHORT_NAME);
        ++snapshot->hidden_count;
    }
    const size_t self_total =
            sizeof(g_bootstrap_self_libraries) / sizeof(g_bootstrap_self_libraries[0]);
    for (size_t i = 0; i < self_total; ++i) {
        if (snapshot->self_count >= BOX_CONFIG_MAX_LIBRARIES) {
            break;
        }
        copy_text(snapshot->self[snapshot->self_count], BOX_CONFIG_MAX_LIBRARY_NAME,
                  g_bootstrap_self_libraries[i]);
        ++snapshot->self_count;
    }
    const size_t shim_total =
            sizeof(g_bootstrap_shim_libraries) / sizeof(g_bootstrap_shim_libraries[0]);
    for (size_t i = 0; i < shim_total; ++i) {
        if (snapshot->shim_count >= BOX_CONFIG_MAX_LIBRARIES) {
            break;
        }
        copy_text(snapshot->shim[snapshot->shim_count], BOX_CONFIG_MAX_LIBRARY_NAME,
                  g_bootstrap_shim_libraries[i]);
        ++snapshot->shim_count;
    }
    const size_t directory_total =
            sizeof(g_bootstrap_owned_directories) / sizeof(g_bootstrap_owned_directories[0]);
    for (size_t i = 0; i < directory_total; ++i) {
        if (snapshot->directory_count >= BOX_CONFIG_MAX_DIRECTORIES) {
            break;
        }
        copy_text(snapshot->directories[snapshot->directory_count],
                  BOX_CONFIG_MAX_DIRECTORY_LENGTH, g_bootstrap_owned_directories[i]);
        ++snapshot->directory_count;
    }
}

// 编译期兜底表落成一份快照。首次调用时分配一次，之后复用：查询函数都是热路径，绝不能
// 在这里分配。
// C: 旧实现是函数内 static const 对象由 lambda 初始化（编译器负责 once 语义）；C 里用
//    pthread_once 保证同一次序，并把结果放在一个永不释放的堆对象上。
static pthread_once_t g_bootstrap_once = PTHREAD_ONCE_INIT;
static config_snapshot_t *g_bootstrap = NULL;

static void bootstrap_init(void) {
    config_snapshot_t *snapshot = (config_snapshot_t *)calloc(1, sizeof(*snapshot));
    if (snapshot == NULL) {
        return;
    }
    fill_bootstrap(snapshot);
    g_bootstrap = snapshot;
}

static const config_snapshot_t *bootstrap(void) {
    pthread_once(&g_bootstrap_once, bootstrap_init);
    return g_bootstrap;
}

// 当前快照：已发布的下发版本，否则编译期兜底。无锁、无分配（一次 acquire 读）。
static const config_snapshot_t *current(void) {
    config_snapshot_t *loaded = atomic_load_explicit(&g_snapshot, memory_order_acquire);
    if (loaded != NULL) {
        return loaded;
    }
    const config_snapshot_t *fallback = bootstrap();
    // 兜底分配失败（OOM）时返回一份空表：所有查询都变成 false，但不会解引用空指针。
    static config_snapshot_t empty_snapshot;
    return fallback != NULL ? fallback : &empty_snapshot;
}

// 把一份 LibrarySets 装进定长快照。空桶沿用 base 的对应桶（下发侧可能只发一部分）。
static void fill_from_sets(config_snapshot_t *snapshot, const box_config_library_sets_t *sets) {
    if (sets->has_hidden) {
        snapshot->hidden_count = 0;
        for (size_t i = 0; i < sets->hidden.count; ++i) {
            if (snapshot->hidden_count >= BOX_CONFIG_MAX_LIBRARIES) {
                LOGW("config: the hidden library list is truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_LIBRARIES);
                break;
            }
            normalize_short(box_name_list_at(&sets->hidden, i),
                            snapshot->hidden[snapshot->hidden_count], BOX_CONFIG_SHORT_NAME);
            ++snapshot->hidden_count;
        }
    }
    if (sets->has_self) {
        snapshot->self_count = 0;
        for (size_t i = 0; i < sets->self.count; ++i) {
            if (snapshot->self_count >= BOX_CONFIG_MAX_LIBRARIES) {
                LOGW("config: the self library list is truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_LIBRARIES);
                break;
            }
            copy_text(snapshot->self[snapshot->self_count], BOX_CONFIG_MAX_LIBRARY_NAME,
                      basename_of(box_name_list_at(&sets->self, i)));
            ++snapshot->self_count;
        }
    }
    if (sets->has_shim) {
        snapshot->shim_count = 0;
        for (size_t i = 0; i < sets->shim.count; ++i) {
            if (snapshot->shim_count >= BOX_CONFIG_MAX_LIBRARIES) {
                LOGW("config: the shim library list is truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_LIBRARIES);
                break;
            }
            copy_text(snapshot->shim[snapshot->shim_count], BOX_CONFIG_MAX_LIBRARY_NAME,
                      basename_of(box_name_list_at(&sets->shim, i)));
            ++snapshot->shim_count;
        }
    }
    if (sets->has_directories) {
        snapshot->directory_count = 0;
        for (size_t i = 0; i < sets->directories.count; ++i) {
            if (snapshot->directory_count >= BOX_CONFIG_MAX_DIRECTORIES) {
                LOGW("config: the owned directory list is truncated at %zu entries",
                     (size_t)BOX_CONFIG_MAX_DIRECTORIES);
                break;
            }
            copy_text(snapshot->directories[snapshot->directory_count],
                      BOX_CONFIG_MAX_DIRECTORY_LENGTH,
                      box_name_list_at(&sets->directories, i));
            ++snapshot->directory_count;
        }
    }
}

static size_t commit(const box_config_library_sets_t *sets) {
    config_state_ensure();
    if (g_publish_mutex == NULL) {
        return 0;
    }

    box_config_publish_listener_t listener = NULL;
    size_t hidden_count = 0;
    pthread_mutex_lock(g_publish_mutex);
    {
        const config_snapshot_t *previous =
                atomic_load_explicit(&g_snapshot, memory_order_acquire);
        // 新快照按全零分配：不做逐字段重置，fill_from_sets 只覆盖带标志的桶。
        config_snapshot_t *fresh = (config_snapshot_t *)calloc(1, sizeof(*fresh));
        if (fresh == NULL) {
            pthread_mutex_unlock(g_publish_mutex);
            LOGE("config: out of memory, the published list is unchanged");
            return 0;
        }
        if (previous != NULL) {
            memcpy(fresh, previous, sizeof(*fresh));
        } else {
            fill_bootstrap(fresh);
        }
        fill_from_sets(fresh, sets);
        hidden_count = fresh->hidden_count;
        // 先整份填好再换指针：读者要么看到旧快照、要么看到新快照。
        atomic_store_explicit(&g_snapshot, fresh, memory_order_release);
        // 监听者在锁外调用：它可能反过来查询本模块。
        listener = atomic_load_explicit(&g_listener, memory_order_acquire);
    }
    pthread_mutex_unlock(g_publish_mutex);

    LOGI("config: published %zu hidden / %zu self / %zu shim / %zu owned entries",
         hidden_count, box_config_self_library_count(), box_config_shim_library_count(),
         box_config_directory_count());
    if (listener != NULL) {
        listener();
    }
    return hidden_count;
}

// ---------------------------------------------------------------------------
// LibrarySets
// ---------------------------------------------------------------------------

void box_config_library_sets_init(box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return;
    }
    memset(sets, 0, sizeof(*sets));
    // C: 旧实现是 std::vector 按需增长；C 版一上来就按线格式上限分配四份表，保证
    //    push 永不失败，调用方（socket 解析）不需要处理「表满」以外的失败路径。
    //    分配失败时各表 count_capacity 为 0，push 返回 false，上层照常报错。
    box_name_list_acquire(&sets->hidden, BOX_CONFIG_MAX_LIBRARIES,
                          BOX_CONFIG_MAX_LIBRARY_NAME);
    box_name_list_acquire(&sets->self, BOX_CONFIG_MAX_LIBRARIES, BOX_CONFIG_MAX_LIBRARY_NAME);
    box_name_list_acquire(&sets->shim, BOX_CONFIG_MAX_LIBRARIES, BOX_CONFIG_MAX_LIBRARY_NAME);
    box_name_list_acquire(&sets->directories, BOX_CONFIG_MAX_DIRECTORIES,
                          BOX_CONFIG_MAX_DIRECTORY_LENGTH);
}

void box_config_library_sets_free(box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return;
    }
    box_name_list_release(&sets->hidden);
    box_name_list_release(&sets->shim);
    box_name_list_release(&sets->self);
    box_name_list_release(&sets->directories);
    memset(sets, 0, sizeof(*sets));
}

bool box_config_library_sets_is_empty(const box_config_library_sets_t *sets) {
    if (sets == NULL) {
        return true;
    }
    return !sets->has_hidden && !sets->has_self && !sets->has_shim && !sets->has_directories;
}

size_t box_config_publish(const box_config_library_sets_t *sets) {
    if (sets == NULL || box_config_library_sets_is_empty(sets)) {
        return 0;
    }
    return commit(sets);
}

size_t box_config_publish_hidden(const box_name_list_t *hidden) {
    if (hidden == NULL) {
        return 0;
    }
    box_config_library_sets_t sets;
    box_config_library_sets_init(&sets);
    sets.has_hidden = true;
    box_name_list_copy(&sets.hidden, hidden);
    const size_t applied = commit(&sets);
    box_config_library_sets_free(&sets);
    return applied;
}

void box_config_set_publish_listener(box_config_publish_listener_t listener) {
    config_state_ensure();
    atomic_store_explicit(&g_listener, listener, memory_order_release);
}

// ---------------------------------------------------------------------------
// 查询
// ---------------------------------------------------------------------------

bool box_config_is_self_library(const char *basename) {
    if (basename == NULL || basename[0] == '\0') {
        return false;
    }
    const config_snapshot_t *snapshot = current();
    const char *name = basename_of(basename);
    for (size_t i = 0; i < snapshot->self_count; ++i) {
        if (strcmp(name, snapshot->self[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool box_config_is_hidden_library(const char *path_or_name) {
    if (path_or_name == NULL || path_or_name[0] == '\0') {
        return false;
    }
    // 同一份快照里查两张表：热路径上不要重复读原子量。
    const config_snapshot_t *snapshot = current();
    const char *name = basename_of(path_or_name);
    for (size_t i = 0; i < snapshot->hidden_count; ++i) {
        if (short_name_matches(name, snapshot->hidden[i])) {
            return true;
        }
    }
    // 框架自己的库一律要隐藏：即使 service 还没下发完整名单，注入库也不能在 maps 里
    // 露出来。这条兜底让「隐藏名单」不必与「自身名单」严格同步。
    for (size_t i = 0; i < snapshot->self_count; ++i) {
        if (strcmp(name, snapshot->self[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool box_config_is_owned_directory(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return false;
    }
    const config_snapshot_t *snapshot = current();
    for (size_t i = 0; i < snapshot->directory_count; ++i) {
        if (snapshot->directories[i][0] != '\0' &&
            strstr(path, snapshot->directories[i]) != NULL) {
            return true;
        }
    }
    return false;
}

bool box_config_is_shim_library(const char *basename) {
    if (basename == NULL || basename[0] == '\0') {
        return false;
    }
    const config_snapshot_t *snapshot = current();
    const char *name = basename_of(basename);
    for (size_t i = 0; i < snapshot->shim_count; ++i) {
        if (strcmp(name, snapshot->shim[i]) == 0) {
            return true;
        }
    }
    return false;
}

size_t box_config_self_library_count(void) {
    return current()->self_count;
}

const char *box_config_self_library_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->self_count ? snapshot->self[index] : NULL;
}

size_t box_config_hidden_library_count(void) {
    return current()->hidden_count;
}

const char *box_config_hidden_library_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->hidden_count ? snapshot->hidden[index] : NULL;
}

size_t box_config_directory_count(void) {
    return current()->directory_count;
}

const char *box_config_directory_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->directory_count ? snapshot->directories[index] : NULL;
}

size_t box_config_shim_library_count(void) {
    return current()->shim_count;
}

const char *box_config_shim_library_at(size_t index) {
    const config_snapshot_t *snapshot = current();
    return index < snapshot->shim_count ? snapshot->shim[index] : NULL;
}
