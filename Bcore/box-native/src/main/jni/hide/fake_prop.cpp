#include "hide/hide.h"

#include <string.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include <sys/system_properties.h>

#include "hook/hook.h"
#include "log.h"

namespace box {
namespace {

// 属性名长度上限。API 26+ 已取消 32 字节限制，这里给一个足够大的固定值。
constexpr size_t kMaxFakeNameLength = 128;
// 属性值上限由 bionic 定义（PROP_VALUE_MAX）。
constexpr size_t kMaxFakeValueLength = PROP_VALUE_MAX;
constexpr size_t kMaxFakeProps = 64;

// 表项：version 是 seqlock 标记（奇数 = 正在改写，偶数 = 内容稳定）。
// 写者持 writer_mutex()，读者完全不持锁：属性读取会出现在 fork 出来的单线程子进程
// 与信号处理路径里，这些场景下这把锁永远解不开。
struct FakeProp {
    std::atomic<uint32_t> version{0};
    char name[kMaxFakeNameLength] = {};
    char value[kMaxFakeValueLength] = {};
};

// 固定数组：表项地址在整个进程生命周期内不变，因此永远不会出现“读者拿着已释放的
// 指针”。
FakeProp g_fake_props[kMaxFakeProps];

// 只保护写者，读者一次都不碰。
std::mutex &writer_mutex() {
    // 永不析构：本库会被 LD_PRELOAD 进访客进程，退出时跑析构器会撞上 bionic 的
    // "pthread_mutex_destroy called on a destroyed mutex"。
    static std::mutex *mutex = new std::mutex();
    return *mutex;
}

// 查表结果。调用方必须自己留一份拷贝 —— 表项随时可能被改写。
struct FakeValue {
    char bytes[kMaxFakeValueLength];
};

// 无锁查表：命中把伪造值拷进 out 并返回 true。版本号在拷贝前后各读一次，不相等说明
// 写者正好在改这一行，按“未命中”处理。
bool lookup_value(const char *name, FakeValue &out) {
    if (name == nullptr || name[0] == '\0') {
        return false;
    }
    for (FakeProp &prop : g_fake_props) {
        const uint32_t version = prop.version.load(std::memory_order_acquire);
        if ((version & 1u) != 0) {
            continue;  // 正在改写
        }
        if (prop.name[0] == '\0') {
            continue;  // 空槽位
        }
        if (strncmp(prop.name, name, kMaxFakeNameLength) != 0) {
            continue;
        }
        memcpy(out.bytes, prop.value, sizeof(out.bytes));
        std::atomic_thread_fence(std::memory_order_acquire);
        if (prop.version.load(std::memory_order_relaxed) != version) {
            continue;  // 拷贝期间被改写，放弃这一项
        }
        return true;
    }
    return false;
}

bool table_empty() {
    std::lock_guard<std::mutex> lock(writer_mutex());
    for (FakeProp &prop : g_fake_props) {
        if (prop.name[0] != '\0') {
            return false;
        }
    }
    return true;
}

// 命中伪造表时的写入语义：严格复刻 bionic，只复制 strlen(value)+1 个字节，永不清零
// 补齐。`__system_property_get` 的签名没有长度参数，调用方缓冲区大小由真实值长度
// 决定；补齐语义会写出远多于真机的字节，直接踩坏调用方的栈。
size_t copy_value(char *dest, size_t dest_size, const char *value) {
    if (dest == nullptr || dest_size == 0 || value == nullptr) {
        return 0;
    }
    const size_t length = strnlen(value, dest_size - 1);
    if (length != 0) {
        memcpy(dest, value, length);
    }
    dest[length] = '\0';
    return length;
}

using GetFn = int (*)(const char *, char *);
using PropCallback = void (*)(void *, const char *, const char *, uint32_t);
using ReadCallbackFn = void (*)(const prop_info *, PropCallback, void *);
using ReadFn = int (*)(const prop_info *, char *, char *);

Hook::Slot g_get;
Hook::Slot g_read;
Hook::Slot g_read_callback;

GetFn real_get() {
    return reinterpret_cast<GetFn>(Hook::slot_get(g_get));
}

ReadFn real_read() {
    return reinterpret_cast<ReadFn>(Hook::slot_get(g_read));
}

ReadCallbackFn real_read_callback() {
    return reinterpret_cast<ReadCallbackFn>(Hook::slot_get(g_read_callback));
}

// ---------------------------------------------------------------------------
// Hook 实现
// ---------------------------------------------------------------------------
//
// 三条 hook 都只做一件事：按属性名查表，命中就把伪造值交给调用方，未命中完全透传。
// 刻意不接管 __system_property_find，也不自造 prop_info：交出去的永远是真正的
// prop_info，任何我们控制不了的访问路径（serial / update / 按偏移直读）都安全。
// hook 体内也不打日志：liblog 判断日志级别时自己就会读属性，等于递归回调。

int hooked_get(const char *name, char *value) {
    FakeValue fake;
    if (value != nullptr && lookup_value(name, fake)) {
        // 只写 strlen(伪造值)+1 个字节（bionic 语义），绝不补齐。
        return static_cast<int>(copy_value(value, kMaxFakeValueLength, fake.bytes));
    }
    if (GetFn original = real_get()) {
        return original(name, value);
    }
    // 没有 trampoline 时也要维持 bionic 的契约：读不到就是空串 + 返回 0。
    if (value != nullptr) {
        value[0] = '\0';
    }
    return 0;
}

// 只是为了问出 `__system_property_read` 拿不到的那个属性名。
struct NameCapture {
    char *name;
    size_t size;
    bool captured;
};

void capture_name(void *raw, const char *name, const char *, uint32_t) {
    NameCapture *capture = static_cast<NameCapture *>(raw);
    if (name == nullptr || capture->captured) {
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
bool name_of(const prop_info *info, char *out, size_t out_size) {
    ReadCallbackFn read_callback = real_read_callback();
    if (read_callback == nullptr || info == nullptr || out == nullptr || out_size == 0) {
        return false;
    }
    NameCapture capture{out, out_size, false};
    read_callback(info, capture_name, &capture);
    return capture.captured;
}

int hooked_read(const prop_info *info, char *name, char *value) {
    ReadFn original = real_read();
    if (original == nullptr) {
        if (value != nullptr) {
            value[0] = '\0';
        }
        return 0;
    }
    // 先让 bionic 按真实值读一遍（写出的字节数与真机一致），再按属性名替换。
    // 全程不解析 info，因此对任何来源的 prop_info 都安全。
    const int result = original(info, name, value);
    if (value == nullptr) {
        return result;
    }
    char fallback_name[kMaxFakeNameLength];
    const char *key = name;
    if (key == nullptr) {
        if (!name_of(info, fallback_name, sizeof(fallback_name))) {
            return result;
        }
        key = fallback_name;
    }
    FakeValue fake;
    if (lookup_value(key, fake)) {
        // 与 bionic 的 Read 一致：返回值是写入的值长度。
        return static_cast<int>(copy_value(value, kMaxFakeValueLength, fake.bytes));
    }
    return result;
}

// 读真实 prop_info 时套一层回调，按回调拿到的属性名做替换。
struct SubstituteCookie {
    PropCallback callback;
    void *cookie;
};

// serial 原样透传：调用方可能拿它跟 __system_property_serial(同一个 pi) 的结果比对，
// 而 pi 是真的，只有原样透传才能让两处一致。
void substituting_callback(void *raw, const char *name, const char *value, uint32_t serial) {
    SubstituteCookie *context = static_cast<SubstituteCookie *>(raw);
    FakeValue fake;
    if (lookup_value(name, fake)) {
        context->callback(context->cookie, name, fake.bytes, serial);
        return;
    }
    context->callback(context->cookie, name, value, serial);
}

void hooked_read_callback(const prop_info *info, PropCallback callback, void *cookie) {
    // 回调为空时 bionic 自己就会崩；不接管，交给原实现保持行为一致。
    ReadCallbackFn original = real_read_callback();
    if (callback == nullptr || original == nullptr) {
        return;
    }
    // cookie 必须放在栈上转递：原实现是同步调用回调的。
    SubstituteCookie context{callback, cookie};
    original(info, substituting_callback, &context);
}

// ---------------------------------------------------------------------------
// 安装
// ---------------------------------------------------------------------------

struct DefaultProp {
    const char *name;
    const char *value;
};

constexpr DefaultProp kDefaultFakeProps[] = {
    {"ro.product.brand", "samsung"},
    {"ro.product.model", "SM-F9560"},
    {"ro.product.device", "q6q"},
    {"ro.product.manufacturer", "samsung"},
};

Hook::Once g_install_once;
int g_installed_count = 0;

int do_install() {
    if (table_empty()) {
        for (const DefaultProp &prop : kDefaultFakeProps) {
            Hide::set_fake_property(prop.name, prop.value);
        }
    }

    Hook::Installer installer("libc.so");
    if (!installer.valid()) {
        return 0;
    }

    // 三个入口都是“取值”而不是“定位”，安装顺序无关紧要；任一装不上的后果只是对应
    // 接口退回真实值，不会崩。
    installer.hook("__system_property_get",
                   reinterpret_cast<dobby_dummy_func_t>(&hooked_get), g_get);
    installer.hook("__system_property_read",
                   reinterpret_cast<dobby_dummy_func_t>(&hooked_read), g_read);
    installer.hook("__system_property_read_callback",
                   reinterpret_cast<dobby_dummy_func_t>(&hooked_read_callback),
                   g_read_callback);

    // 槽位为空意味着“替换进去了但没拿到原始实现”，此时透传分支失效，读非伪造属性
    // 会当成不存在。正常路径上不会发生，一旦发生值得单独报一条。
    if (!Hook::slot_available(g_get) || !Hook::slot_available(g_read) ||
        !Hook::slot_available(g_read_callback)) {
        LOGE("fake_prop: missing original for get=%d read=%d read_callback=%d; "
             "non-faked properties will read as empty",
             Hook::slot_available(g_get) ? 1 : 0, Hook::slot_available(g_read) ? 1 : 0,
             Hook::slot_available(g_read_callback) ? 1 : 0);
    }

    LOGI("fake_prop: installed %zu hook(s)", installer.installed());
    return static_cast<int>(installer.installed());
}

}  // namespace

int Hide::install_fake_prop_hooks() {
    if (!g_install_once.begin()) {
        return g_installed_count;
    }
    g_installed_count = do_install();
    g_install_once.finish();
    return g_installed_count;
}

bool Hide::set_fake_property(const char *name, const char *value) {
    if (name == nullptr || value == nullptr) {
        return false;
    }
    // 用 strnlen 而不是 strlen：入参不保证以 NUL 结尾（属性表来自宿主配置）。
    const size_t name_length = strnlen(name, kMaxFakeNameLength);
    const size_t value_length = strnlen(value, kMaxFakeValueLength);
    if (name_length == 0 || name_length >= kMaxFakeNameLength) {
        return false;
    }
    // 伪造值的长度直接决定我们往调用方缓冲区里写多少字节，kMaxFakeValueLength 是唯一
    // 的硬上限（与 bionic 的 valuelen < PROP_VALUE_MAX 一致）。
    if (value_length >= kMaxFakeValueLength) {
        return false;
    }

    bool stored = false;
    bool table_full = false;
    {
        std::lock_guard<std::mutex> lock(writer_mutex());
        FakeProp *slot = nullptr;
        // 已存在则原地更新，槽位地址不变。
        for (FakeProp &prop : g_fake_props) {
            if (prop.name[0] != '\0' && strcmp(prop.name, name) == 0) {
                slot = &prop;
                break;
            }
        }
        if (slot == nullptr) {
            for (FakeProp &prop : g_fake_props) {
                if (prop.name[0] == '\0') {
                    slot = &prop;
                    break;
                }
            }
        }
        if (slot == nullptr) {
            table_full = true;
        } else {
            // seqlock 写序列：置奇数 → release 栅栏 → 改内容 → 置偶数（release）。
            // 先把整段清零再 memcpy，保证任何中间时刻 name 都是合法的 NUL 结尾字符串。
            const uint32_t version = slot->version.load(std::memory_order_relaxed);
            slot->version.store(version | 1u, std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_release);
            memset(slot->name, 0, sizeof(slot->name));
            memset(slot->value, 0, sizeof(slot->value));
            memcpy(slot->name, name, name_length);
            memcpy(slot->value, value, value_length);
            slot->version.store((version | 1u) + 1u, std::memory_order_release);
            stored = true;
        }
    }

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

void Hide::clear_fake_properties() {
    std::lock_guard<std::mutex> lock(writer_mutex());
    for (FakeProp &prop : g_fake_props) {
        if (prop.name[0] == '\0') {
            continue;
        }
        const uint32_t version = prop.version.load(std::memory_order_relaxed);
        prop.version.store(version | 1u, std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_release);
        prop.name[0] = '\0';
        prop.version.store((version | 1u) + 1u, std::memory_order_release);
    }
}

}  // namespace box
