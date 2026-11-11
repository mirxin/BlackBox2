#include "framework_config.h"

#include <atomic>
#include <cstring>
#include <mutex>

#include "log.h"

// 名单表的实现：编译期兜底 + 运行期下发的不可变快照。
//
// 读路径（maps 过滤器、dl_iterate_phdr、GOT 过滤、svc 扫描）每行 / 每个模块都会走，
// 所以快照是**定长数组**，查询只做 strcmp + 一次 acquire 读，不分配、不加锁、
// 不做系统调用。归一化（去目录、去 lib 前缀、去 .so 后缀）只在发布时做一次。
namespace box::config {
namespace {

constexpr size_t kShortName = 64;

struct Snapshot {
    size_t hidden_count = 0;
    char hidden[kMaxLibraries][kShortName] = {};

    size_t self_count = 0;
    char self[kMaxLibraries][kMaxLibraryName] = {};

    size_t shim_count = 0;
    char shim[kMaxLibraries][kMaxLibraryName] = {};

    size_t directory_count = 0;
    char directories[kMaxDirectories][kMaxDirectoryLength] = {};

    size_t probe_count = 0;
    char probes[kMaxLibraries][kMaxLibraryName] = {};
};

std::mutex &publish_mutex() {
    // heap-new 且不析构：本库会被 LD_PRELOAD 进访客进程，静态析构器在 fork 出来的
    // 父子进程里各跑一遍会踩 bionic 的 FORTIFY（同 preload.cpp 的注释）。
    static std::mutex *mutex = new std::mutex();
    return *mutex;
}

std::atomic<PublishListener> &listener_slot() {
    static std::atomic<PublishListener> *slot = new std::atomic<PublishListener>(nullptr);
    return *slot;
}

// 当前快照。旧快照永不释放：vfork 出来的子进程可能还在读它。
std::atomic<const Snapshot *> &snapshot_slot() {
    static std::atomic<const Snapshot *> *slot = new std::atomic<const Snapshot *>(nullptr);
    return *slot;
}

void copy_text(char *out, size_t size, const char *source) {
    if (out == nullptr || size == 0) {
        return;
    }
    if (source == nullptr) {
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

// "libfoo.so" / "libfoo" / "foo.so" / "foo" → "foo"。带目录时先取 basename。
void normalize_short(const std::string &input, char *out, size_t size) {
    const char *name = input.c_str();
    const char *slash = strrchr(name, '/');
    if (slash != nullptr) {
        name = slash + 1;
    }
    std::string value(name);
    if (value.size() > 3 && value.compare(0, 3, "lib") == 0) {
        value.erase(0, 3);
    }
    if (value.size() > 3 && value.compare(value.size() - 3, 3, ".so") == 0) {
        value.resize(value.size() - 3);
    }
    copy_text(out, size, value.c_str());
}

// basename 与一个短名条目是否等价（四种写法都认）。
bool short_name_matches(const char *basename, const char *entry) {
    if (basename == nullptr || entry == nullptr || entry[0] == '\0') {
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

const char *basename_of(const char *path) {
    if (path == nullptr) {
        return nullptr;
    }
    const char *slash = strrchr(path, '/');
    return slash != nullptr ? slash + 1 : path;
}

// 从编译期兜底表填一份快照（不含运行期下发内容）。
void fill_bootstrap(Snapshot *snapshot) {
    if (snapshot == nullptr) {
        return;
    }
    for (const char *name : kBootstrapHiddenLibraries) {
        if (snapshot->hidden_count >= kMaxLibraries) {
            break;
        }
        normalize_short(name, snapshot->hidden[snapshot->hidden_count], kShortName);
        ++snapshot->hidden_count;
    }
    for (const char *name : kBootstrapSelfLibraries) {
        if (snapshot->self_count >= kMaxLibraries) {
            break;
        }
        copy_text(snapshot->self[snapshot->self_count], kMaxLibraryName, name);
        ++snapshot->self_count;
    }
    for (const char *name : kBootstrapShimLibraries) {
        if (snapshot->shim_count >= kMaxLibraries) {
            break;
        }
        copy_text(snapshot->shim[snapshot->shim_count], kMaxLibraryName, name);
        ++snapshot->shim_count;
    }
    for (const char *name : kBootstrapOwnedDirectories) {
        if (snapshot->directory_count >= kMaxDirectories) {
            break;
        }
        copy_text(snapshot->directories[snapshot->directory_count], kMaxDirectoryLength, name);
        ++snapshot->directory_count;
    }
    for (const char *name : kBootstrapProbeModules) {
        if (snapshot->probe_count >= kMaxLibraries) {
            break;
        }
        copy_text(snapshot->probes[snapshot->probe_count], kMaxLibraryName, name);
        ++snapshot->probe_count;
    }
}

// 编译期兜底表落成一份快照。函数内静态：C++11 起初始化线程安全，且这里只有数组
// 拷贝、没有堆分配 —— 查询函数都是 noexcept，绝不能在这里抛 bad_alloc。
const Snapshot &bootstrap() {
    static const Snapshot snapshot = [] {
        Snapshot value;
        fill_bootstrap(&value);
        return value;
    }();
    return snapshot;
}

// 当前快照：已发布的下发版本，否则编译期兜底。所有查询都会先经过这里，
// **无锁、无分配**（只有一次 atomic acquire 读）。
const Snapshot *current() noexcept {
    const Snapshot *loaded = snapshot_slot().load(std::memory_order_acquire);
    return loaded != nullptr ? loaded : &bootstrap();
}

// 把一份 LibrarySets 装进定长快照。空桶沿用 base 的对应桶（下发侧可能只发一部分）。
void fill_from_sets(Snapshot *snapshot, const LibrarySets &sets) {
    if (snapshot == nullptr) {
        return;
    }

    if (sets.has_hidden) {
        snapshot->hidden_count = 0;
        for (const std::string &name : sets.hidden) {
            if (snapshot->hidden_count >= kMaxLibraries) {
                LOGW("config: the hidden library list is truncated at %zu entries",
                     kMaxLibraries);
                break;
            }
            normalize_short(name, snapshot->hidden[snapshot->hidden_count], kShortName);
            ++snapshot->hidden_count;
        }
    }
    if (sets.has_self) {
        snapshot->self_count = 0;
        for (const std::string &name : sets.self) {
            if (snapshot->self_count >= kMaxLibraries) {
                LOGW("config: the self library list is truncated at %zu entries", kMaxLibraries);
                break;
            }
            const char *base_name = basename_of(name.c_str());
            copy_text(snapshot->self[snapshot->self_count], kMaxLibraryName, base_name);
            ++snapshot->self_count;
        }
    }
    if (sets.has_shim) {
        snapshot->shim_count = 0;
        for (const std::string &name : sets.shim) {
            if (snapshot->shim_count >= kMaxLibraries) {
                LOGW("config: the shim library list is truncated at %zu entries", kMaxLibraries);
                break;
            }
            const char *base_name = basename_of(name.c_str());
            copy_text(snapshot->shim[snapshot->shim_count], kMaxLibraryName, base_name);
            ++snapshot->shim_count;
        }
    }
    if (sets.has_directories) {
        snapshot->directory_count = 0;
        for (const std::string &name : sets.directories) {
            if (snapshot->directory_count >= kMaxDirectories) {
                LOGW("config: the owned directory list is truncated at %zu entries",
                     kMaxDirectories);
                break;
            }
            copy_text(snapshot->directories[snapshot->directory_count], kMaxDirectoryLength,
                      name.c_str());
            ++snapshot->directory_count;
        }
    }
    if (sets.has_probes) {
        snapshot->probe_count = 0;
        for (const std::string &name : sets.probes) {
            if (snapshot->probe_count >= kMaxLibraries) {
                LOGW("config: the probe module list is truncated at %zu entries", kMaxLibraries);
                break;
            }
            const char *base_name = basename_of(name.c_str());
            copy_text(snapshot->probes[snapshot->probe_count], kMaxLibraryName, base_name);
            ++snapshot->probe_count;
        }
    }
}

size_t commit(const LibrarySets &sets) {
    PublishListener listener = nullptr;
    size_t hidden_count = 0;
    {
        std::lock_guard<std::mutex> lock(publish_mutex());
        const Snapshot *previous = snapshot_slot().load(std::memory_order_acquire);
        auto *fresh = new Snapshot();
        if (previous != nullptr) {
            *fresh = *previous;
        } else {
            fill_bootstrap(fresh);
        }
        fill_from_sets(fresh, sets);
        hidden_count = fresh->hidden_count;
        // 先整份填好再换指针：读者要么看到旧快照、要么看到新快照。
        snapshot_slot().store(fresh, std::memory_order_release);
        // 监听者在锁外调用：它可能反过来查询本模块。
        listener = listener_slot().load(std::memory_order_acquire);
    }
    LOGI("config: published %zu hidden / %zu self / %zu shim / %zu owned / %zu probe entries",
         hidden_count, self_library_count(), shim_library_count(),
         directory_count(), probe_count());
    if (listener != nullptr) {
        listener();
    }
    return hidden_count;
}

}  // namespace

size_t publish(const LibrarySets &sets) {
    return commit(sets);
}

size_t publish_hidden(const std::vector<std::string> &hidden) {
    LibrarySets sets;
    sets.has_hidden = true;
    sets.hidden = hidden;
    return commit(sets);
}

void set_publish_listener(PublishListener listener) {
    listener_slot().store(listener, std::memory_order_release);
}

bool is_self_library(const char *basename) noexcept {
    if (basename == nullptr || basename[0] == '\0') {
        return false;
    }
    const Snapshot *snapshot = current();
    const char *name = basename_of(basename);
    for (size_t i = 0; i < snapshot->self_count; ++i) {
        if (strcmp(name, snapshot->self[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool is_hidden_library(const char *path_or_name) noexcept {
    if (path_or_name == nullptr || path_or_name[0] == '\0') {
        return false;
    }
    // 同一份快照里查两张表：热路径上不要重复读原子量。
    const Snapshot *snapshot = current();
    const char *name = basename_of(path_or_name);
    for (size_t i = 0; i < snapshot->hidden_count; ++i) {
        if (short_name_matches(name, snapshot->hidden[i])) {
            return true;
        }
    }
    // 框架自己的库一律要隐藏：即使 service 还没下发完整名单（或下发时漏了一项），
    // 注入库也不能在 maps 里露出来。这条兜底让「隐藏名单」不必与「自身名单」严格同步。
    for (size_t i = 0; i < snapshot->self_count; ++i) {
        if (strcmp(name, snapshot->self[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool is_owned_directory(const char *path) noexcept {
    if (path == nullptr || path[0] == '\0') {
        return false;
    }
    const Snapshot *snapshot = current();
    for (size_t i = 0; i < snapshot->directory_count; ++i) {
        if (snapshot->directories[i][0] != '\0' &&
            strstr(path, snapshot->directories[i]) != nullptr) {
            return true;
        }
    }
    return false;
}

bool is_probe_module(const char *basename) noexcept {
    if (basename == nullptr || basename[0] == '\0') {
        return false;
    }
    const Snapshot *snapshot = current();
    const char *name = basename_of(basename);
    for (size_t i = 0; i < snapshot->probe_count; ++i) {
        if (strcmp(name, snapshot->probes[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool is_shim_library(const char *basename) noexcept {
    if (basename == nullptr || basename[0] == '\0') {
        return false;
    }
    const Snapshot *snapshot = current();
    const char *name = basename_of(basename);
    for (size_t i = 0; i < snapshot->shim_count; ++i) {
        if (strcmp(name, snapshot->shim[i]) == 0) {
            return true;
        }
    }
    return false;
}

size_t self_library_count() noexcept {
    return current()->self_count;
}

const char *self_library_at(size_t index) noexcept {
    const Snapshot *snapshot = current();
    return index < snapshot->self_count ? snapshot->self[index] : nullptr;
}

size_t hidden_library_count() noexcept {
    return current()->hidden_count;
}

const char *hidden_library_at(size_t index) noexcept {
    const Snapshot *snapshot = current();
    return index < snapshot->hidden_count ? snapshot->hidden[index] : nullptr;
}

size_t directory_count() noexcept {
    return current()->directory_count;
}

const char *directory_at(size_t index) noexcept {
    const Snapshot *snapshot = current();
    return index < snapshot->directory_count ? snapshot->directories[index] : nullptr;
}

size_t probe_count() noexcept {
    return current()->probe_count;
}

const char *probe_at(size_t index) noexcept {
    const Snapshot *snapshot = current();
    return index < snapshot->probe_count ? snapshot->probes[index] : nullptr;
}

size_t shim_library_count() noexcept {
    return current()->shim_count;
}

const char *shim_library_at(size_t index) noexcept {
    const Snapshot *snapshot = current();
    return index < snapshot->shim_count ? snapshot->shim[index] : nullptr;
}

}  // namespace box::config
