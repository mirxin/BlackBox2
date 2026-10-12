#include "fake_prop.h"

#include <dlfcn.h>
#include <string.h>
#include <time.h>

#include <atomic>
#include <cstdint>
#include <mutex>

#include <sys/system_properties.h>

#include "../io/hook_slot.h"
#include "../log.h"

namespace box::hide {
namespace {

// ---------------------------------------------------------------------------
// 常量
// ---------------------------------------------------------------------------

// 属性名长度上限。API 26+ 已取消 32 字节限制，这里给一个足够大的固定值。
constexpr size_t kMaxFakeNameLength = 128;
// 属性值上限由 bionic 定义，__system_property_get 的调用方按该大小准备缓冲区。
constexpr size_t kMaxFakeValueLength = PROP_VALUE_MAX;
constexpr size_t kMaxFakeProps = 64;

// 伪造属性的 serial。只要与 0 不同，读取方就认为这是一个有效属性。
constexpr uint32_t kFakeSerial = 1;

// ---------------------------------------------------------------------------
// 伪造表
// ---------------------------------------------------------------------------

struct FakeProp {
    std::atomic<bool> used{false};
    char name[kMaxFakeNameLength] = {};
    char value[kMaxFakeValueLength] = {};
};

// 固定数组：__system_property_find 需要返回稳定的 prop_info 指针，
// 因此表项地址在整个进程生命周期内不能变化（不能用会 realloc 的容器）。
FakeProp g_fake_props[kMaxFakeProps];

std::mutex &table_mutex() {
    static std::mutex mutex;
    return mutex;
}

struct PropSnapshot {
    char name[kMaxFakeNameLength];
    char value[kMaxFakeValueLength];
};

// 调用方必须持有 table_mutex()。
bool snapshot_by_name_locked(const char *name, PropSnapshot &out) {
    if (name == nullptr) {
        return false;
    }
    for (FakeProp &prop : g_fake_props) {
        if (prop.used.load(std::memory_order_acquire) && strcmp(prop.name, name) == 0) {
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

void copy_value(char *dest, size_t dest_size, const char *value) {
    if (dest == nullptr || dest_size == 0 || value == nullptr) {
        return;
    }
    strncpy(dest, value, dest_size - 1);
    dest[dest_size - 1] = '\0';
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

box::io::HookSlot<GetFn> g_get;
box::io::HookSlot<FindFn> g_find;
box::io::HookSlot<ReadCallbackFn> g_read_callback;
box::io::HookSlot<ReadFn> g_read;
box::io::HookSlot<SerialFn> g_serial;
box::io::HookSlot<WaitFn> g_wait;

// ---------------------------------------------------------------------------
// Hook 实现
// ---------------------------------------------------------------------------

int hooked_get(const char *name, char *value) {
    PropSnapshot snapshot;
    if (snapshot_by_name(name, snapshot)) {
        copy_value(value, kMaxFakeValueLength, snapshot.value);
        return static_cast<int>(strlen(snapshot.value));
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
        context->callback(context->cookie, name, snapshot.value, kFakeSerial);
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
        callback(cookie, snapshot.name, snapshot.value, kFakeSerial);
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
        copy_value(value, kMaxFakeValueLength, snapshot.value);
        return static_cast<int>(strlen(snapshot.value));
    }
    if (auto original = g_read.get()) {
        const int result = original(info, name, value);
        if (name != nullptr && value != nullptr) {
            PropSnapshot by_name;
            if (snapshot_by_name(name, by_name)) {
                copy_value(value, kMaxFakeValueLength, by_name.value);
                return static_cast<int>(strlen(by_name.value));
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
        return kFakeSerial;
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
            *new_serial = kFakeSerial;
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

struct FakePropInstaller {
    void *libc = nullptr;
    int installed = 0;

    template <typename Fn, typename HookedFn>
    void hook(const char *name, HookedFn hooked, box::io::HookSlot<Fn> &slot) {
        void *target = libc != nullptr ? dlsym(libc, name) : nullptr;
        if (target == nullptr) {
            LOGW("fake_prop: symbol %s not found", name);
            return;
        }
        if (box::io::install_hook_slot(target, hooked, slot, name)) {
            ++installed;
        }
    }
};

int do_install() {
    if (table_empty()) {
        for (const DefaultProp &prop : kDefaultFakeProps) {
            set_fake_property(prop.name, prop.value);
        }
    }

    void *libc = dlopen("libc.so", RTLD_NOW | RTLD_LOCAL);
    if (libc == nullptr) {
        LOGE("fake_prop: dlopen libc.so failed: %s", dlerror());
        return 0;
    }

    FakePropInstaller installer;
    installer.libc = libc;
    // 先接管 read_callback：hooked_find 依赖它已就绪才会把伪造 prop_info 交出去。
    installer.hook("__system_property_read_callback", hooked_read_callback, g_read_callback);
    installer.hook("__system_property_get", hooked_get, g_get);
    installer.hook("__system_property_read", hooked_read, g_read);
    installer.hook("__system_property_serial", hooked_serial, g_serial);
    installer.hook("__system_property_wait", hooked_wait, g_wait);
    installer.hook("__system_property_find", hooked_find, g_find);

    LOGI("fake_prop: installed %d hook(s)", installer.installed);
    return installer.installed;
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
    if (value_length >= kMaxFakeValueLength) {
        return false;
    }

    std::lock_guard<std::mutex> lock(table_mutex());
    // 已存在则原地更新，保持已交出去的 prop_info 指针仍然有效。
    for (FakeProp &prop : g_fake_props) {
        if (prop.used.load(std::memory_order_acquire) && strcmp(prop.name, name) == 0) {
            memset(prop.value, 0, sizeof(prop.value));
            memcpy(prop.value, value, value_length);
            return true;
        }
    }
    for (FakeProp &prop : g_fake_props) {
        if (!prop.used.load(std::memory_order_acquire)) {
            memset(prop.name, 0, sizeof(prop.name));
            memset(prop.value, 0, sizeof(prop.value));
            memcpy(prop.name, name, name_length);
            memcpy(prop.value, value, value_length);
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
