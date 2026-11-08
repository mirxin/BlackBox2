#include "redirect.h"

#include <string.h>

#include <atomic>
#include <mutex>
#include <string>

#include "io_util.h"
#include "path_trace.h"
#include "path_util.h"
#include "redirect_map.h"

// 重定向状态与映射入口。映射规则本身在 redirect_map.cpp（纯函数），这里只负责配置
// 发布、快照读取，以及给 hook 用的零分配路径缓冲。
namespace box::io {
namespace {

std::mutex g_config_mutex;
int g_config_user_id = 0;
int g_config_vpid = -1;
std::string g_config_internal;
std::string g_config_external;
std::string g_config_host;
std::atomic<const RedirectSnapshot *> g_snapshot{nullptr};

// 零分配路径槽池：每个线程 8 个 PATH_MAX 槽位，按顺序循环取用
// （apply_redirect_buf 占 1 槽，redirect_at_path_buf 占 2 槽）。槽位会被后续调用
// 覆盖，故不能把槽指针跨过一次深层 libc 调用保存（realpath 之类改用 std::string 版）。
struct PathArena {
    char slots[8][PATH_MAX];
    size_t next = 0;
};

thread_local PathArena g_path_arena;

char *acquire_path_slot() {
    char *slot = g_path_arena.slots[g_path_arena.next];
    g_path_arena.next = (g_path_arena.next + 1) % 8;
    return slot;
}

std::string trim_trailing_slashes(const std::string &value) {
    std::string result = value;
    while (result.size() > 1 && result.back() == '/') {
        result.pop_back();
    }
    return result;
}

void copy_trimmed(char *out, size_t capacity, const std::string &value) {
    const std::string trimmed = trim_trailing_slashes(value);
    size_t length = trimmed.size();
    if (length >= capacity) {
        length = capacity - 1;
    }
    memcpy(out, trimmed.data(), length);
    out[length] = '\0';
}

// 每次发布一份新快照，旧的不释放（vfork 子进程可能还在读）。
void publish_snapshot_locked() {
    auto *snapshot = new RedirectSnapshot{};
    snapshot->user_id = g_config_user_id < 0 ? 0 : g_config_user_id;
    snapshot->vpid = g_config_vpid;
    copy_trimmed(snapshot->internal_prefix, sizeof(snapshot->internal_prefix),
                 g_config_internal);
    copy_trimmed(snapshot->external_prefix, sizeof(snapshot->external_prefix),
                 g_config_external);
    copy_trimmed(snapshot->host_package, sizeof(snapshot->host_package), g_config_host);
    g_snapshot.store(snapshot, std::memory_order_release);
}

// 把相对路径解析成 guest 视角的绝对路径；已在绝对路径时原样返回。
const char *resolve_absolute(const char *path, char *buffer) {
    if (path[0] == '/') {
        return path;
    }
    if (redirect_snapshot() == nullptr) {
        return nullptr;
    }
    return resolve_at_path_into(AT_FDCWD, path, buffer, PATH_MAX) ? buffer : nullptr;
}

// 映射结果写进 out；未命中时返回 nullptr。相对路径即使未命中也会归一成绝对路径。
const char *redirect_path(char *out, size_t out_size, const char *path,
                          const RedirectSnapshot *config) {
    thread_local char resolved[PATH_MAX];
    const char *absolute = resolve_absolute(path, resolved);
    if (absolute == nullptr) {
        return nullptr;
    }

    if (map_guest_path(absolute, *config, out, out_size)) {
        normalize_path_in_place(out);
        return out;
    }
    if (path[0] == '/') {
        return nullptr;
    }
    normalize_path_in_place(resolved);
    return resolved;
}

}  // namespace

void set_redirect_user_id(int user_id) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config_user_id = user_id < 0 ? 0 : user_id;
    publish_snapshot_locked();
}

void set_internal_directory_prefix(const char *prefix) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config_internal = prefix == nullptr ? "" : prefix;
    publish_snapshot_locked();
}

void set_external_directory_prefix(const char *prefix) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config_external = prefix == nullptr ? "" : prefix;
    publish_snapshot_locked();
}

void set_host_package_name(const char *package) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config_host = package == nullptr ? "" : package;
    publish_snapshot_locked();
}

void set_vpid(int vpid) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config_vpid = vpid;
    publish_snapshot_locked();
}

int redirect_vpid() {
    return g_config_vpid;
}

const RedirectSnapshot *redirect_snapshot() {
    return g_snapshot.load(std::memory_order_acquire);
}

void refresh_redirect_snapshot() {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    publish_snapshot_locked();
}

const char *apply_redirect(const char *path, std::string &storage) {
    if (path == nullptr) {
        return path;
    }
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return path;
    }

    // 缓冲放线程局部而不是栈上：apply_redirect 是每个 io hook 的必经之路。
    thread_local char mapped[PATH_MAX];
    const char *result = redirect_path(mapped, sizeof(mapped), path, config);
    if (result == nullptr || strcmp(result, path) == 0) {
        trace_path_map("redirect", path, nullptr);
        return path;
    }
    storage.assign(result);
    trace_path_map("redirect", path, storage.c_str());
    return storage.c_str();
}

const char *apply_redirect_into(const char *path, char *out, size_t out_size) {
    if (path == nullptr || out == nullptr || out_size == 0) {
        return path;
    }
    // 每条退出路径都保证 out 是空串或完整结果。
    out[0] = '\0';
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return path;
    }

    const char *result = redirect_path(out, out_size, path, config);
    if (result == nullptr) {
        // 映射未命中；映射失败时 out 可能留下半截内容，明确清空。
        out[0] = '\0';
        trace_path_map("redirect", path, nullptr);
        return path;
    }
    if (strcmp(result, path) == 0) {
        out[0] = '\0';
        trace_path_map("redirect", path, nullptr);
        return path;
    }
    const size_t length = strlen(result);
    if (length >= out_size) {
        out[0] = '\0';
        trace_path_map("redirect-overflow", path, nullptr);
        return path;
    }
    if (result != out) {
        memmove(out, result, length + 1);
    }
    trace_path_map("redirect", path, out);
    return out;
}

bool is_virtual_path(const char *path) {
    const RedirectSnapshot *config = redirect_snapshot();
    return config != nullptr && path_is_virtual_under(path, *config);
}

const char *reverse_redirect_into(const char *path, char *out, size_t out_size) {
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return nullptr;
    }
    return reverse_map_path(path, *config, out, out_size);
}

AtPath redirect_at_path(int dirfd, const char *pathname) {
    AtPath at;
    at.dirfd = dirfd;
    at.original = pathname;
    if (pathname == nullptr) {
        return at;
    }

    // 相对路径必须先按 dirfd 解析成 guest 视角的绝对路径，否则内核会基于真实 dirfd
    // 解析，绕过虚拟根。
    const std::string full = resolve_at_path(dirfd, pathname);
    if (full.empty()) {
        return at;
    }
    if (apply_redirect(full.c_str(), at.storage) != full.c_str()) {
        at.dirfd = AT_FDCWD;
        return at;
    }

    // 没命中映射但路径已被解析成绝对路径：保留它并把 dirfd 归一成 AT_FDCWD，保证
    // 下发的一定是刚解析好的那条路径。
    if (full != pathname) {
        at.storage = full;
        at.dirfd = AT_FDCWD;
    }
    return at;
}

const char *apply_redirect_buf(const char *path) {
    if (path == nullptr) {
        return path;
    }
    // 每次调用占一个新槽：open 拿到映射结果后还会经过 open filter，回调内部若再次
    // 进入 open，外层正在用的路径不会被覆盖。
    return apply_redirect_into(path, acquire_path_slot(), PATH_MAX);
}

AtPathView redirect_at_path_buf(int dirfd, const char *pathname) {
    AtPathView at;
    at.dirfd = dirfd;
    at.original = pathname;
    if (pathname == nullptr) {
        return at;
    }

    // full 与 mapped 必须是两块独立缓冲：映射时边读输入边写输出，别名会破坏输入。
    char *full = acquire_path_slot();
    char *mapped = acquire_path_slot();

    if (!resolve_at_path_into(dirfd, pathname, full, PATH_MAX)) {
        return at;
    }

    const char *result = apply_redirect_into(full, mapped, PATH_MAX);
    if (result == mapped) {
        at.mapped = mapped;
        at.dirfd = AT_FDCWD;
    } else if (full[0] != '\0' && strcmp(full, pathname) != 0) {
        // 没命中映射，但 full 是解析出的绝对路径：直接下发并归一 dirfd。
        at.mapped = full;
        at.dirfd = AT_FDCWD;
    }
    return at;
}

}  // namespace box::io
