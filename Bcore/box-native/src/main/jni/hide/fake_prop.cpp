#include "fake_prop.h"

#include <string.h>
#include <time.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include <sys/system_properties.h>

#include "hook/hook_slot.h"
#include "hook/libc/libc_hook.h"
#include "log.h"

namespace box::hide {
namespace {

// ---------------------------------------------------------------------------
// 常量
// ---------------------------------------------------------------------------

// 属性名长度上限。API 26+ 已取消 32 字节限制，这里给一个足够大的固定值。
constexpr size_t kMaxFakeNameLength = 128;
// 属性值上限由 bionic 定义（PROP_VALUE_MAX）。注意这**不是**「调用方缓冲区一定这么大」：
// `__system_property_get` 的签名没有长度参数，调用方可以按真实值长度准备更小的缓冲区，
// 所以我们的写入长度必须复刻 bionic（strlen+1，不补齐）—— 详见 copy_value 的注释。
constexpr size_t kMaxFakeValueLength = PROP_VALUE_MAX;
constexpr size_t kMaxFakeProps = 64;

// 伪造属性的 serial 由值长度编码得到（见 serial_for_value_length），不再用固定常量：
// 固定值会让任何按 bionic 语义解长度的读者算出一个错误的值长度。

// ---------------------------------------------------------------------------
// 伪造表
// ---------------------------------------------------------------------------

// 表项必须**在偏移 0 处**就是一段合法 prop_info 头：serial(uint32) → value[92] →
// name[]（柔性成员）。原因见下面 info_for_name / entry_from_info：这两条路径会把
// 表项地址当作 prop_info* 交出去，任何**没有被我们接管**的访问者（例如直接用
// dlsym 拿到 __system_property_serial 的库，或按结构体偏移读字段的检测代码）都会
// 按 bionic 的布局解引用它。布局不一致时那些访问读到的是别的字段的字节 —— 既可能
// 把长度解成一个天文数字，也可能被当成字符串去 strlen 而越过数组尾部。
//
// 所以 serial / value / name 三个字段的实际布局与 bionic `prop_info` 完全对齐
// （bionic：serial 4 字节 + value[PROP_VALUE_MAX] ，name 是紧随其后的柔性成员，
// sizeof(prop_info)==96），`used` 这类我们自己的状态一律排在 name 之后。
struct FakeProp {
    std::atomic<uint32_t> serial{0};
    char value[kMaxFakeValueLength] = {};
    char name[kMaxFakeNameLength] = {};
    std::atomic<bool> used{false};
};

// 布局契约：与 bionic prop_info 的字段偏移逐项对齐，改错就是让别人读垃圾。
static_assert(sizeof(FakeProp::value) == PROP_VALUE_MAX,
              "value[] must match bionic PROP_VALUE_MAX");
static_assert(offsetof(FakeProp, value) == sizeof(uint32_t),
              "serial must be 4 bytes at offset 0, value[] must follow immediately");
static_assert(offsetof(FakeProp, name) == sizeof(uint32_t) + PROP_VALUE_MAX,
              "name[] must sit exactly where bionic prop_info::name[] sits (offset 96)");

// 固定数组：__system_property_find 需要返回稳定的 prop_info 指针，
// 因此表项地址在整个进程生命周期内不能变化（不能用会 realloc 的容器）。
FakeProp g_fake_props[kMaxFakeProps];

std::mutex &table_mutex() {
    // 永不析构：本库会被 LD_PRELOAD 进访客进程，退出时跑析构器会撞上 bionic 的
    // "pthread_mutex_destroy called on a destroyed mutex"（详见 preload.cpp）。
    static std::mutex *mutex = new std::mutex();
    return *mutex;
}

struct PropSnapshot {
    uint32_t serial;
    char name[kMaxFakeNameLength];
    char value[kMaxFakeValueLength];
};

// bionic 把值长度编码在 serial 的最高字节（`SERIAL_VALUE_LEN(serial) = serial >> 24`），
// 且最低位是「正在被改写」的 dirty 标志。伪造表项必须用同一个编码：任何绕过我们
// hook 的读者（见 FakeProp 的注释）都会拿这个 serial 解出长度，再按长度 memcpy。
constexpr uint32_t serial_for_value_length(size_t length) {
    return static_cast<uint32_t>(length) << 24;
}

// 调用方必须持有 table_mutex()。
bool snapshot_by_name_locked(const char *name, PropSnapshot &out) {
    if (name == nullptr) {
        return false;
    }
    for (FakeProp &prop : g_fake_props) {
        if (prop.used.load(std::memory_order_acquire) && strcmp(prop.name, name) == 0) {
            out.serial = prop.serial;
            memcpy(out.name, prop.name, sizeof(out.name));
            memcpy(out.value, prop.value, sizeof(out.value));
            return true;
        }
    }
    return false;
}

bool snapshot_by_name(const char *name, PropSnapshot &out) {
    std::lock_guard<std::mutex> lock(table_mutex());
    return snapshot_by_name_locked(name, out);
}

// 把外部拿到的 prop_info 指针还原成表项；不是我们的表项则返回 nullptr。
const FakeProp *entry_from_info(const prop_info *info) {
    const uintptr_t address = reinterpret_cast<uintptr_t>(info);
    const uintptr_t begin = reinterpret_cast<uintptr_t>(g_fake_props);
    const uintptr_t end = begin + sizeof(g_fake_props);
    if (address < begin || address >= end) {
        return nullptr;
    }
    if ((address - begin) % sizeof(FakeProp) != 0) {
        return nullptr;
    }
    return reinterpret_cast<const FakeProp *>(info);
}

bool snapshot_by_info(const prop_info *info, PropSnapshot &out) {
    const FakeProp *prop = entry_from_info(info);
    if (prop == nullptr) {
        return false;
    }
    std::lock_guard<std::mutex> lock(table_mutex());
    if (!prop->used.load(std::memory_order_acquire)) {
        return false;
    }
    out.serial = prop->serial;
    memcpy(out.name, prop->name, sizeof(out.name));
    memcpy(out.value, prop->value, sizeof(out.value));
    return true;
}

const prop_info *info_for_name(const char *name) {
    if (name == nullptr) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(table_mutex());
    for (FakeProp &prop : g_fake_props) {
        if (prop.used.load(std::memory_order_acquire) && strcmp(prop.name, name) == 0) {
            return reinterpret_cast<const prop_info *>(&prop);
        }
    }
    return nullptr;
}

// 命中伪造表时的写入语义。
//
// `__system_property_get(const char *name, char *value)` 的签名里**没有长度参数**，
// 长度契约完全由 bionic 的写入行为隐含：它只写 strlen(真实值)+1 个字节（见
// `SystemProperties::ReadMutablePropertyValue` 的 `memcpy(value, pi->value, len+1)`；
// 属性不存在时只写 `value[0]=0`）。因此「调用方缓冲区开多大」是由真实值长度决定的，
// 现实里存在大量使用很小栈缓冲区的调用点（加固壳的检测代码、老 SDK）。
//
// 这里曾经是 `strncpy(dest, value, dest_size-1); dest[dest_size-1]=0;`，那是 strncpy
// 的「补齐」语义：src 比 n 短时它把剩余字节全部填 0，于是**无论值多长都必然写满
// 92 字节**。一次命中就是 76~91 字节的栈溢出，症状恰好是调用方函数返回时
// `F libc : stack corruption detected (-fstack-protector)` → SIGABRT —— 崩溃点落在
// **调用方**的 canary 校验上，栈里根本没有我们的帧，极易被误判成对方壳的自我校验。
//
// 正确做法是严格复刻 bionic：只复制 strlen(value)+1 个字节，永不清零补齐。
// 这样我们写出的字节数与「同一个属性在真机上会写多少」完全一致，剩下的长度风险只剩
// 一个纯粹的产品约束：**伪造值要与真实机型处于同一量级**。当前默认值（samsung /
// SM-F9560 / q6q）的字节数都不超过真机 Samsung 机型会报出的长度，也就是说任何能在
// 真机 SM-F9560 上正常工作的调用方，在我们这里同样不会溢出。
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

// ---------------------------------------------------------------------------
// 原函数槽位
// ---------------------------------------------------------------------------

using GetFn = int (*)(const char *, char *);
using FindFn = const prop_info *(*)(const char *);
using PropCallback = void (*)(void *, const char *, const char *, uint32_t);
using ReadCallbackFn = void (*)(const prop_info *, PropCallback, void *);
using ReadFn = int (*)(const prop_info *, char *, char *);
using SerialFn = uint32_t (*)(const prop_info *);
using WaitFn = bool (*)(const prop_info *, uint32_t, uint32_t *, const struct timespec *);

box::hook::HookSlot<GetFn> g_get;
box::hook::HookSlot<FindFn> g_find;
box::hook::HookSlot<ReadCallbackFn> g_read_callback;
box::hook::HookSlot<ReadFn> g_read;
box::hook::HookSlot<SerialFn> g_serial;
box::hook::HookSlot<WaitFn> g_wait;

// ---------------------------------------------------------------------------
// Hook 实现
// ---------------------------------------------------------------------------

// 一次性诊断：把「谁在读伪造属性」记下来。
//
// 这类崩溃的表现是**在调用方的栈上**检测到 canary 被写坏，栈里完全没有我们的帧，
// 因此无法从 tombstone 反推是不是属性伪造引起的。这里只在启动早期记录前若干次命中
// （属性名 + 伪造值长度），让下一次日志能直接对齐「崩溃前最后一次伪造读取」。
// 定位完成后可以整段删除。
void log_served(const char *name, size_t length) {
    constexpr int kLogLimit = 8;
    static std::atomic<int> served{0};
    if (served.load(std::memory_order_relaxed) >= kLogLimit) {
        return;
    }
    if (served.fetch_add(1, std::memory_order_relaxed) < kLogLimit) {
        LOGI("fake_prop: served %s (%zu bytes)", name, length);
    }
}

int hooked_get(const char *name, char *value) {
    PropSnapshot snapshot;
    if (snapshot_by_name(name, snapshot)) {
        // 只写 strlen(伪造值)+1 个字节（bionic 语义），绝不补齐。
        const size_t written = copy_value(value, kMaxFakeValueLength, snapshot.value);
        log_served(name, written);
        return static_cast<int>(written);
    }
    if (auto original = g_get.get()) {
        return original(name, value);
    }
    return 0;
}

// 读真实 prop_info 时套一层回调，按回调拿到的属性名做替换。
struct SubstituteCookie {
    PropCallback callback;
    void *cookie;
};

void substituting_callback(void *raw, const char *name, const char *value, uint32_t serial) {
    auto *context = static_cast<SubstituteCookie *>(raw);
    PropSnapshot snapshot;
    if (name != nullptr && snapshot_by_name(name, snapshot)) {
        context->callback(context->cookie, name, snapshot.value, snapshot.serial);
        return;
    }
    context->callback(context->cookie, name, value, serial);
}

void hooked_read_callback(const prop_info *info, PropCallback callback, void *cookie) {
    if (callback == nullptr) {
        return;
    }
    // 我们自己伪造的 prop_info：直接回答，不落到原函数。
    PropSnapshot snapshot;
    if (snapshot_by_info(info, snapshot)) {
        callback(cookie, snapshot.name, snapshot.value, snapshot.serial);
        return;
    }
    if (auto original = g_read_callback.get()) {
        SubstituteCookie context{callback, cookie};
        original(info, substituting_callback, &context);
        return;
    }
    LOGW("fake_prop: read_callback has no trampoline; passthrough");
}

int hooked_read(const prop_info *info, char *name, char *value) {
    PropSnapshot snapshot;
    if (snapshot_by_info(info, snapshot)) {
        copy_value(name, PROP_NAME_MAX, snapshot.name);
        // 返回值与 bionic 的 Read 一致：写入的值长度。
        return static_cast<int>(copy_value(value, kMaxFakeValueLength, snapshot.value));
    }
    if (auto original = g_read.get()) {
        const int result = original(info, name, value);
        if (name != nullptr && value != nullptr) {
            PropSnapshot by_name;
            if (snapshot_by_name(name, by_name)) {
                return static_cast<int>(
                        copy_value(value, kMaxFakeValueLength, by_name.value));
            }
        }
        return result;
    }
    return 0;
}

const prop_info *hooked_find(const char *name) {
    // 只有 read_callback 已被接管时，才能安全地把我们自己的 prop_info 交出去；
    // 否则系统库会拿它去调用原版 read_callback，读到伪造结构体里的垃圾。
    if (g_read_callback.available()) {
        if (const prop_info *info = info_for_name(name)) {
            return info;
        }
    }
    if (auto original = g_find.get()) {
        return original(name);
    }
    return nullptr;
}

uint32_t hooked_serial(const prop_info *info) {
    PropSnapshot snapshot;
    if (snapshot_by_info(info, snapshot)) {
        // 返回与表项 serial 一致的值：绕过我们的读者若拿它解长度，得到的是真实值长度。
        return snapshot.serial;
    }
    if (auto original = g_serial.get()) {
        return original(info);
    }
    return 0;
}

bool hooked_wait(const prop_info *info, uint32_t old_serial, uint32_t *new_serial,
                 const struct timespec *timeout) {
    PropSnapshot snapshot;
    if (snapshot_by_info(info, snapshot)) {
        if (new_serial != nullptr) {
            *new_serial = snapshot.serial;
        }
        return true;
    }
    if (auto original = g_wait.get()) {
        return original(info, old_serial, new_serial, timeout);
    }
    return false;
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

bool table_empty() {
    std::lock_guard<std::mutex> lock(table_mutex());
    for (FakeProp &prop : g_fake_props) {
        if (prop.used.load(std::memory_order_acquire)) {
            return false;
        }
    }
    return true;
}

int do_install() {
    if (table_empty()) {
        for (const DefaultProp &prop : kDefaultFakeProps) {
            set_fake_property(prop.name, prop.value);
        }
    }

    box::hook::libc::Installer installer("libc.so");
    if (!installer.valid()) {
        return 0;
    }

    // 先接管 read_callback：hooked_find 依赖它已就绪才会把伪造 prop_info 交出去。
    installer.hook("__system_property_read_callback", hooked_read_callback,
                   g_read_callback);
    installer.hook("__system_property_get", hooked_get, g_get);
    installer.hook("__system_property_read", hooked_read, g_read);
    installer.hook("__system_property_serial", hooked_serial, g_serial);
    installer.hook("__system_property_wait", hooked_wait, g_wait);
    installer.hook("__system_property_find", hooked_find, g_find);

    LOGI("fake_prop: installed %zu hook(s)", installer.installed());
    return static_cast<int>(installer.installed());
}

}  // namespace

int install_fake_prop_hooks() {
    static std::once_flag once;
    static int installed = 0;
    std::call_once(once, []() { installed = do_install(); });
    return installed;
}

bool set_fake_property(const char *name, const char *value) {
    if (name == nullptr || value == nullptr) {
        return false;
    }
    const size_t name_length = strlen(name);
    const size_t value_length = strlen(value);
    if (name_length == 0 || name_length >= kMaxFakeNameLength) {
        return false;
    }
    // 伪造值的长度直接决定我们往调用方缓冲区里写多少字节（见 copy_value 的注释）：
    // kMaxFakeValueLength 是唯一的硬上限。默认表最长 8 字节，与真机机型名同量级。
    if (value_length >= kMaxFakeValueLength) {
        return false;
    }

    std::lock_guard<std::mutex> lock(table_mutex());
    // 已存在则原地更新，保持已交出去的 prop_info 指针仍然有效。
    for (FakeProp &prop : g_fake_props) {
        if (prop.used.load(std::memory_order_acquire) && strcmp(prop.name, name) == 0) {
            memset(prop.value, 0, sizeof(prop.value));
            memcpy(prop.value, value, value_length);
            prop.serial = serial_for_value_length(value_length);
            return true;
        }
    }
    for (FakeProp &prop : g_fake_props) {
        if (!prop.used.load(std::memory_order_acquire)) {
            memset(prop.name, 0, sizeof(prop.name));
            memset(prop.value, 0, sizeof(prop.value));
            memcpy(prop.name, name, name_length);
            memcpy(prop.value, value, value_length);
            prop.serial = serial_for_value_length(value_length);
            prop.used.store(true, std::memory_order_release);
            LOGI("fake_prop: %s = %s", name, value);
            return true;
        }
    }
    LOGW("fake_prop: table full, drop %s", name);
    return false;
}

void clear_fake_properties() {
    std::lock_guard<std::mutex> lock(table_mutex());
    for (FakeProp &prop : g_fake_props) {
        prop.used.store(false, std::memory_order_release);
    }
}

}  // namespace box::hide
