#include "hide/hide.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#include <sys/system_properties.h>

#include "hook/hook.h"
#include "log.h"

// 属性名长度上限。API 26+ 已取消 32 字节限制，这里给一个足够大的固定值。
#define BOX_HIDE_MAX_FAKE_NAME_LENGTH 128
// 属性值上限由 bionic 定义（PROP_VALUE_MAX）。
#define BOX_HIDE_MAX_FAKE_VALUE_LENGTH PROP_VALUE_MAX
#define BOX_HIDE_MAX_FAKE_PROPS 64

// 表项：version 是 seqlock 标记（奇数 = 正在改写，偶数 = 内容稳定）。
// 写者持 writer_mutex()，读者完全不持锁：属性读取会出现在 fork 出来的单线程子进程
// 与信号处理路径里，这些场景下这把锁永远解不开。
typedef struct box_hide_fake_prop {
    _Atomic(uint32_t) version;
    char name[BOX_HIDE_MAX_FAKE_NAME_LENGTH];
    char value[BOX_HIDE_MAX_FAKE_VALUE_LENGTH];
} box_hide_fake_prop_t;

// 固定数组：表项地址在整个进程生命周期内不变，因此永远不会出现“读者拿着已释放的
// 指针”。
static box_hide_fake_prop_t g_fake_props[BOX_HIDE_MAX_FAKE_PROPS];

// 只保护写者，读者一次都不碰。
//
// C: 旧实现用函数内 static 的 std::mutex*（堆上分配、永不析构）。C 里用静态初始化的
//    pthread_mutex_t 达到同样的效果：不存在析构，也就不会撞上 bionic 的
//    "pthread_mutex_destroy called on a destroyed mutex"，而且不需要处理分配失败。
static pthread_mutex_t g_writer_mutex = PTHREAD_MUTEX_INITIALIZER;

static void writer_lock(void) {
    pthread_mutex_lock(&g_writer_mutex);
}

static void writer_unlock(void) {
    pthread_mutex_unlock(&g_writer_mutex);
}

// 查表结果。调用方必须自己留一份拷贝 —— 表项随时可能被改写。
typedef struct box_hide_fake_value {
    char bytes[BOX_HIDE_MAX_FAKE_VALUE_LENGTH];
} box_hide_fake_value_t;

// 无锁查表：命中把伪造值拷进 out 并返回 true。版本号在拷贝前后各读一次，不相等说明
// 写者正好在改这一行，按“未命中”处理。
static bool lookup_value(const char *name, box_hide_fake_value_t *out) {
    if (name == NULL || name[0] == '\0') {
        return false;
    }
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        box_hide_fake_prop_t *prop = &g_fake_props[i];
        const uint32_t version = atomic_load_explicit(&prop->version, memory_order_acquire);
        if ((version & 1u) != 0) {
            continue;  // 正在改写
        }
        if (prop->name[0] == '\0') {
            continue;  // 空槽位
        }
        if (strncmp(prop->name, name, BOX_HIDE_MAX_FAKE_NAME_LENGTH) != 0) {
            continue;
        }
        memcpy(out->bytes, prop->value, sizeof(out->bytes));
        atomic_thread_fence(memory_order_acquire);
        if (atomic_load_explicit(&prop->version, memory_order_relaxed) != version) {
            continue;  // 拷贝期间被改写，放弃这一项
        }
        return true;
    }
    return false;
}

static bool table_empty(void) {
    writer_lock();
    bool empty = true;
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        if (g_fake_props[i].name[0] != '\0') {
            empty = false;
            break;
        }
    }
    writer_unlock();
    return empty;
}

// 命中伪造表时的写入语义：严格复刻 bionic，只复制 strlen(value)+1 个字节，永不清零
// 补齐。`__system_property_get` 的签名没有长度参数，调用方缓冲区大小由真实值长度
// 决定；补齐语义会写出远多于真机的字节，直接踩坏调用方的栈。
static size_t copy_value(char *dest, size_t dest_size, const char *value) {
    if (dest == NULL || dest_size == 0 || value == NULL) {
        return 0;
    }
    const size_t length = strnlen(value, dest_size - 1);
    if (length != 0) {
        memcpy(dest, value, length);
    }
    dest[length] = '\0';
    return length;
}

typedef int (*box_hide_prop_get_fn_t)(const char *, char *);
typedef void (*box_hide_prop_callback_t)(void *, const char *, const char *, uint32_t);
typedef void (*box_hide_prop_read_callback_fn_t)(const prop_info *, box_hide_prop_callback_t,
                                                 void *);
typedef int (*box_hide_prop_read_fn_t)(const prop_info *, char *, char *);

static box_hook_slot_t g_get = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_read = BOX_HOOK_SLOT_INIT;
static box_hook_slot_t g_read_callback = BOX_HOOK_SLOT_INIT;

static box_hide_prop_get_fn_t real_get(void) {
    return (box_hide_prop_get_fn_t)box_hook_slot_get(&g_get);
}

static box_hide_prop_read_fn_t real_read(void) {
    return (box_hide_prop_read_fn_t)box_hook_slot_get(&g_read);
}

static box_hide_prop_read_callback_fn_t real_read_callback(void) {
    return (box_hide_prop_read_callback_fn_t)box_hook_slot_get(&g_read_callback);
}

// ---------------------------------------------------------------------------
// Hook 实现
// ---------------------------------------------------------------------------
//
// 三条 hook 都只做一件事：按属性名查表，命中就把伪造值交给调用方，未命中完全透传。
// 刻意不接管 __system_property_find，也不自造 prop_info：交出去的永远是真正的
// prop_info，任何我们控制不了的访问路径（serial / update / 按偏移直读）都安全。
// hook 体内也不打日志：liblog 判断日志级别时自己就会读属性，等于递归回调。

static int hooked_get(const char *name, char *value) {
    box_hide_fake_value_t fake;
    if (value != NULL && lookup_value(name, &fake)) {
        // 只写 strlen(伪造值)+1 个字节（bionic 语义），绝不补齐。
        return (int)copy_value(value, BOX_HIDE_MAX_FAKE_VALUE_LENGTH, fake.bytes);
    }
    box_hide_prop_get_fn_t original = real_get();
    if (original != NULL) {
        return original(name, value);
    }
    // 没有 trampoline 时也要维持 bionic 的契约：读不到就是空串 + 返回 0。
    if (value != NULL) {
        value[0] = '\0';
    }
    return 0;
}

// 只是为了问出 `__system_property_read` 拿不到的那个属性名。
typedef struct box_hide_name_capture {
    char *name;
    size_t size;
    bool captured;
} box_hide_name_capture_t;

static void capture_name(void *raw, const char *name, const char *value, uint32_t serial) {
    (void)value;
    (void)serial;
    box_hide_name_capture_t *capture = (box_hide_name_capture_t *)raw;
    if (name == NULL || capture->captured) {
        return;
    }
    // 拷一份出来：回调参数只保证在回调期间有效。
    const size_t length = strnlen(name, capture->size - 1);
    memcpy(capture->name, name, length);
    capture->name[length] = '\0';
    capture->captured = true;
}

// `__system_property_read` 第二个参数可以为 null，这时原函数不会写回名字，我们就
// 没有 key 可查。对真 prop_info 问名字有公开接口：__system_property_read_callback
// 会带名字回调一次。回调是同步的，栈上的 capture 不会悬空。
static bool name_of(const prop_info *info, char *out, size_t out_size) {
    box_hide_prop_read_callback_fn_t read_callback = real_read_callback();
    if (read_callback == NULL || info == NULL || out == NULL || out_size == 0) {
        return false;
    }
    box_hide_name_capture_t capture;
    capture.name = out;
    capture.size = out_size;
    capture.captured = false;
    read_callback(info, &capture_name, &capture);
    return capture.captured;
}

static int hooked_read(const prop_info *info, char *name, char *value) {
    box_hide_prop_read_fn_t original = real_read();
    if (original == NULL) {
        if (value != NULL) {
            value[0] = '\0';
        }
        return 0;
    }
    // 先让 bionic 按真实值读一遍（写出的字节数与真机一致），再按属性名替换。
    // 全程不解析 info，因此对任何来源的 prop_info 都安全。
    const int result = original(info, name, value);
    if (value == NULL) {
        return result;
    }
    char fallback_name[BOX_HIDE_MAX_FAKE_NAME_LENGTH];
    const char *key = name;
    if (key == NULL) {
        if (!name_of(info, fallback_name, sizeof(fallback_name))) {
            return result;
        }
        key = fallback_name;
    }
    box_hide_fake_value_t fake;
    if (lookup_value(key, &fake)) {
        // 与 bionic 的 Read 一致：返回值是写入的值长度。
        return (int)copy_value(value, BOX_HIDE_MAX_FAKE_VALUE_LENGTH, fake.bytes);
    }
    return result;
}

// 读真实 prop_info 时套一层回调，按回调拿到的属性名做替换。
typedef struct box_hide_substitute_cookie {
    box_hide_prop_callback_t callback;
    void *cookie;
} box_hide_substitute_cookie_t;

// serial 原样透传：调用方可能拿它跟 __system_property_serial(同一个 pi) 的结果比对，
// 而 pi 是真的，只有原样透传才能让两处一致。
static void substituting_callback(void *raw, const char *name, const char *value,
                                  uint32_t serial) {
    box_hide_substitute_cookie_t *context = (box_hide_substitute_cookie_t *)raw;
    box_hide_fake_value_t fake;
    if (lookup_value(name, &fake)) {
        context->callback(context->cookie, name, fake.bytes, serial);
        return;
    }
    context->callback(context->cookie, name, value, serial);
}

static void hooked_read_callback(const prop_info *info, box_hide_prop_callback_t callback,
                                 void *cookie) {
    // 回调为空时 bionic 自己就会崩；不接管，交给原实现保持行为一致。
    box_hide_prop_read_callback_fn_t original = real_read_callback();
    if (callback == NULL || original == NULL) {
        return;
    }
    // cookie 必须放在栈上转递：原实现是同步调用回调的。
    box_hide_substitute_cookie_t context;
    context.callback = callback;
    context.cookie = cookie;
    original(info, &substituting_callback, &context);
}

// ---------------------------------------------------------------------------
// 安装
// ---------------------------------------------------------------------------

typedef struct box_hide_default_prop {
    const char *name;
    const char *value;
} box_hide_default_prop_t;

static const box_hide_default_prop_t g_default_fake_props[] = {
        {"ro.product.brand", "samsung"},
        {"ro.product.model", "SM-F9560"},
        {"ro.product.device", "q6q"},
        {"ro.product.manufacturer", "samsung"},
};

static box_hook_once_t g_install_once = BOX_HOOK_ONCE_INIT;
static int g_installed_count = 0;

static int do_install(void) {
    if (table_empty()) {
        for (size_t i = 0; i < sizeof(g_default_fake_props) / sizeof(g_default_fake_props[0]); ++i) {
            box_hide_set_fake_property(g_default_fake_props[i].name,
                                       g_default_fake_props[i].value);
        }
    }

    box_hook_installer_t installer;
    box_hook_installer_init(&installer, "libc.so");
    if (!box_hook_installer_valid(&installer)) {
        return 0;
    }

    // 三个入口都是“取值”而不是“定位”，安装顺序无关紧要；任一装不上的后果只是对应
    // 接口退回真实值，不会崩。
    box_hook_installer_hook(&installer, "__system_property_get",
                            (dobby_dummy_func_t)(void (*)(void))&hooked_get, &g_get, false);
    box_hook_installer_hook(&installer, "__system_property_read",
                            (dobby_dummy_func_t)(void (*)(void))&hooked_read, &g_read, false);
    box_hook_installer_hook(&installer, "__system_property_read_callback",
                            (dobby_dummy_func_t)(void (*)(void))&hooked_read_callback,
                            &g_read_callback, false);

    // 槽位为空意味着“替换进去了但没拿到原始实现”，此时透传分支失效，读非伪造属性
    // 会当成不存在。正常路径上不会发生，一旦发生值得单独报一条。
    if (!box_hook_slot_available(&g_get) || !box_hook_slot_available(&g_read) ||
        !box_hook_slot_available(&g_read_callback)) {
        LOGE("fake_prop: missing original for get=%d read=%d read_callback=%d; "
             "non-faked properties will read as empty",
             box_hook_slot_available(&g_get) ? 1 : 0,
             box_hook_slot_available(&g_read) ? 1 : 0,
             box_hook_slot_available(&g_read_callback) ? 1 : 0);
    }

    LOGI("fake_prop: installed %zu hook(s)", box_hook_installer_installed_count(&installer));
    return (int)box_hook_installer_installed_count(&installer);
}

int box_hide_install_fake_prop_hooks(void) {
    if (!box_hook_once_begin(&g_install_once)) {
        return g_installed_count;
    }
    g_installed_count = do_install();
    box_hook_once_finish(&g_install_once);
    return g_installed_count;
}

bool box_hide_set_fake_property(const char *name, const char *value) {
    if (name == NULL || value == NULL) {
        return false;
    }
    // 用 strnlen 而不是 strlen：入参不保证以 NUL 结尾（属性表来自宿主配置）。
    const size_t name_length = strnlen(name, BOX_HIDE_MAX_FAKE_NAME_LENGTH);
    const size_t value_length = strnlen(value, BOX_HIDE_MAX_FAKE_VALUE_LENGTH);
    if (name_length == 0 || name_length >= BOX_HIDE_MAX_FAKE_NAME_LENGTH) {
        return false;
    }
    // 伪造值的长度直接决定我们往调用方缓冲区里写多少字节，kMaxFakeValueLength 是唯一
    // 的硬上限（与 bionic 的 valuelen < PROP_VALUE_MAX 一致）。
    if (value_length >= BOX_HIDE_MAX_FAKE_VALUE_LENGTH) {
        return false;
    }

    bool stored = false;
    bool table_full = false;
    writer_lock();
    box_hide_fake_prop_t *slot = NULL;
    // 已存在则原地更新，槽位地址不变。
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        if (g_fake_props[i].name[0] != '\0' && strcmp(g_fake_props[i].name, name) == 0) {
            slot = &g_fake_props[i];
            break;
        }
    }
    if (slot == NULL) {
        for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
            if (g_fake_props[i].name[0] == '\0') {
                slot = &g_fake_props[i];
                break;
            }
        }
    }
    if (slot == NULL) {
        table_full = true;
    } else {
        // seqlock 写序列：置奇数 → release 栅栏 → 改内容 → 置偶数（release）。
        // 先把整段清零再 memcpy，保证任何中间时刻 name 都是合法的 NUL 结尾字符串。
        const uint32_t version = atomic_load_explicit(&slot->version, memory_order_relaxed);
        atomic_store_explicit(&slot->version, version | 1u, memory_order_relaxed);
        atomic_thread_fence(memory_order_release);
        memset(slot->name, 0, sizeof(slot->name));
        memset(slot->value, 0, sizeof(slot->value));
        memcpy(slot->name, name, name_length);
        memcpy(slot->value, value, value_length);
        atomic_store_explicit(&slot->version, (version | 1u) + 1u, memory_order_release);
        stored = true;
    }
    writer_unlock();

    // 日志一律留在锁外：liblog 判断日志级别时会自己读属性，而那条路径可能再一次进到
    // 我们的 hook 里。
    if (table_full) {
        LOGW("fake_prop: table full, drop %s", name);
        return false;
    }
    if (stored) {
        LOGI("fake_prop: %s = %s", name, value);
    }
    return stored;
}

void box_hide_clear_fake_properties(void) {
    writer_lock();
    for (size_t i = 0; i < BOX_HIDE_MAX_FAKE_PROPS; ++i) {
        box_hide_fake_prop_t *prop = &g_fake_props[i];
        if (prop->name[0] == '\0') {
            continue;
        }
        const uint32_t version = atomic_load_explicit(&prop->version, memory_order_relaxed);
        atomic_store_explicit(&prop->version, version | 1u, memory_order_relaxed);
        atomic_thread_fence(memory_order_release);
        prop->name[0] = '\0';
        atomic_store_explicit(&prop->version, (version | 1u) + 1u, memory_order_release);
    }
    writer_unlock();
}
