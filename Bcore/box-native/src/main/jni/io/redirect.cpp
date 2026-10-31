#include "redirect.h"

#include <string.h>

#include <atomic>
#include <mutex>
#include <string>

#include "io_util.h"
#include "path_util.h"

namespace box::io {
namespace {

constexpr const char kVirtualMarker[] = "/xin.micro.blackboxa64/virtual";
constexpr const char kVirtualFilesMarker[] = "/xin.micro.blackboxa64/files/virtual";
constexpr const char kDataData[] = "/data/data";
constexpr const char kDataUser[] = "/data/user";
constexpr const char kDataUserDe[] = "/data/user_de";
constexpr const char kStorageEmulated[] = "/storage/emulated";

const char *const kExternalAliases[] = {
        "/sdcard",
        "/mnt/sdcard",
        "/storage/self/primary",
        "/storage/emulated/legacy",
};

std::mutex g_config_mutex;
int g_config_user_id = 0;
std::string g_config_internal;
std::string g_config_external;
std::string g_config_host;
std::atomic<const RedirectSnapshot *> g_snapshot{nullptr};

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

// 旧快照不释放：execve 的 vfork 子进程可能仍在读取它。
void publish_snapshot_locked() {
    auto *snapshot = new RedirectSnapshot{};
    snapshot->user_id = g_config_user_id < 0 ? 0 : g_config_user_id;
    copy_trimmed(snapshot->internal_prefix, sizeof(snapshot->internal_prefix),
                 g_config_internal);
    copy_trimmed(snapshot->external_prefix, sizeof(snapshot->external_prefix),
                 g_config_external);
    copy_trimmed(snapshot->host_package, sizeof(snapshot->host_package), g_config_host);
    g_snapshot.store(snapshot, std::memory_order_release);
}

bool path_under_or_equal(const char *path, const char *root) {
    if (root == nullptr || root[0] == '\0' || strcmp(root, "/") == 0) {
        return false;
    }
    const size_t length = strlen(root);
    if (strncmp(path, root, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}

bool path_strictly_under(const char *path, const char *root) {
    if (root == nullptr || root[0] == '\0' || strcmp(root, "/") == 0) {
        return false;
    }
    const size_t length = strlen(root);
    return strncmp(path, root, length) == 0 && path[length] == '/';
}

bool has_path_boundary(const char *path, const char *prefix) {
    const size_t length = strlen(prefix);
    if (strncmp(path, prefix, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}

const char *uid_suffix(const char *path, const char *prefix) {
    const size_t length = strlen(prefix);
    if (strncmp(path, prefix, length) != 0) {
        return nullptr;
    }
    const char *cursor = path + length;
    if (*cursor < '0' || *cursor > '9') {
        return nullptr;
    }
    while (*cursor >= '0' && *cursor <= '9') {
        ++cursor;
    }
    if (*cursor != '\0' && *cursor != '/') {
        return nullptr;
    }
    return cursor;
}

bool package_matches(const char *path, const char *package) {
    const size_t length = strlen(package);
    return strncmp(path, package, length) == 0 &&
           (path[length] == '\0' || path[length] == '/');
}

bool path_belongs_to_package(const char *path, const char *package) {
    if (package == nullptr || package[0] == '\0') {
        return false;
    }
    const size_t data_data_length = strlen(kDataData);
    if (strncmp(path, kDataData, data_data_length) == 0 && path[data_data_length] == '/') {
        return package_matches(path + data_data_length + 1, package);
    }
    const char *suffix = uid_suffix(path, "/data/user/");
    if (suffix == nullptr) {
        suffix = uid_suffix(path, "/data/user_de/");
    }
    return suffix != nullptr && *suffix == '/' &&
           package_matches(suffix + 1, package);
}

bool is_real_apk_name(const char *path) {
    const char *name = strrchr(path, '/');
    name = name == nullptr ? path : name + 1;
    if (strcmp(name, "base.apk") == 0) {
        return true;
    }
    const size_t length = strlen(name);
    return strncmp(name, "split_", 6) == 0 && length > 10 &&
           strcmp(name + length - 4, ".apk") == 0;
}

const char *alias_suffix(const char *path, const char *alias) {
    const size_t length = strlen(alias);
    if (strncmp(path, alias, length) != 0) {
        return nullptr;
    }
    return path[length] == '\0' || path[length] == '/' ? path + length : nullptr;
}

bool append_root(FixedBuffer &sink, const char *root, const char *suffix) {
    return sink.append(root) && sink.append(suffix);
}

bool append_external_alias(FixedBuffer &sink, const char *root, int user_id,
                           const char *suffix) {
    return sink.append(root) && sink.append(kStorageEmulated) && sink.append("/") &&
           sink.append_decimal(user_id) && sink.append(suffix);
}

bool map_with_config(const char *path, const RedirectSnapshot &config, char *out,
                     size_t out_size) {
    if (path == nullptr || path[0] != '/' || out == nullptr || out_size == 0) {
        return false;
    }
    if (strstr(path, kVirtualMarker) != nullptr ||
        strstr(path, kVirtualFilesMarker) != nullptr) {
        return false;
    }
    if (path_strictly_under(path, config.internal_prefix) ||
        path_strictly_under(path, config.external_prefix)) {
        return false;
    }
    if (path_belongs_to_package(path, config.host_package)) {
        return false;
    }

    const bool has_internal = config.internal_prefix[0] != '\0' &&
                              strcmp(config.internal_prefix, "/") != 0;
    const bool has_external = config.external_prefix[0] != '\0' &&
                              strcmp(config.external_prefix, "/") != 0;
    if (!has_internal && !has_external) {
        return false;
    }

    FixedBuffer sink(out, out_size);
    bool mapped = false;
    if (has_internal && (uid_suffix(path, "/data/user/") != nullptr ||
                         uid_suffix(path, "/data/user_de/") != nullptr)) {
        // 保留 uid：guest 内部的 /data/user/<uid> 仍是同一棵树。
        mapped = append_root(sink, config.internal_prefix, path);
    } else if (has_internal &&
               (strcmp(path, kDataUser) == 0 || strcmp(path, kDataUserDe) == 0)) {
        mapped = append_root(sink, config.internal_prefix, path);
    } else if (has_internal && has_path_boundary(path, kDataData)) {
        const size_t length = strlen(kDataData);
        mapped = sink.append(config.internal_prefix) && sink.append(kDataUser) &&
                 sink.append("/") && sink.append_decimal(config.user_id) &&
                 sink.append(path + length);
    } else if (strncmp(path, "/data/app/~~", 12) == 0 && is_real_apk_name(path)) {
        return false;
    } else if (has_internal && (has_path_boundary(path, "/data/app") ||
                                has_path_boundary(path, "/data/misc"))) {
        mapped = append_root(sink, config.internal_prefix, path);
    } else if (has_external) {
        for (const char *alias : kExternalAliases) {
            const char *suffix = alias_suffix(path, alias);
            if (suffix != nullptr) {
                mapped = append_external_alias(sink, config.external_prefix,
                                               config.user_id, suffix);
                break;
            }
        }
        if (!mapped && strcmp(path, kStorageEmulated) == 0) {
            mapped = append_root(sink, config.external_prefix, path);
        }
        if (!mapped && uid_suffix(path, "/storage/emulated/") != nullptr) {
            mapped = append_root(sink, config.external_prefix, path);
        }
    }
    return mapped && sink.ok;
}

bool path_is_virtual(const char *path, const RedirectSnapshot &config) {
    if (path == nullptr) {
        return false;
    }
    return path_under_or_equal(path, config.internal_prefix) ||
           path_under_or_equal(path, config.external_prefix);
}

const char *resolve_absolute(const char *path, char *buffer) {
    if (path[0] == '/') {
        return path;
    }
    if (redirect_snapshot() == nullptr) {
        return nullptr;
    }
    return resolve_at_path_into(AT_FDCWD, path, buffer, PATH_MAX) ? buffer : nullptr;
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

const RedirectSnapshot *redirect_snapshot() {
    return g_snapshot.load(std::memory_order_acquire);
}

void refresh_redirect_snapshot() {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    publish_snapshot_locked();
}

bool map_redirect_path_into(const char *path, char *out, size_t out_size) {
    const RedirectSnapshot *config = redirect_snapshot();
    return config != nullptr && map_with_config(path, *config, out, out_size);
}

bool map_redirect_path(const char *path, std::string &storage) {
    char mapped[PATH_MAX];
    if (!map_redirect_path_into(path, mapped, sizeof(mapped))) {
        return false;
    }
    storage.assign(mapped);
    return true;
}

const char *apply_redirect(const char *path, std::string &storage) {
    if (path == nullptr) {
        return path;
    }
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return path;
    }

    char resolved[PATH_MAX];
    const char *absolute = resolve_absolute(path, resolved);
    if (absolute == nullptr) {
        return path;
    }

    char mapped[PATH_MAX];
    if (map_with_config(absolute, *config, mapped, sizeof(mapped))) {
        normalize_path_in_place(mapped);
        if (strcmp(mapped, path) == 0) {
            return path;
        }
        storage.assign(mapped);
        return storage.c_str();
    }

    // 未命中映射时，绝对路径保持原样；相对路径仍要转成绝对路径，调用方
    // （尤其是 execve）需要靠它判断目标是否已经位于虚拟树中。
    if (path[0] == '/') {
        return path;
    }
    normalize_path_in_place(resolved);
    if (strcmp(resolved, path) == 0) {
        return path;
    }
    storage.assign(resolved);
    return storage.c_str();
}

const char *apply_redirect_into(const char *path, char *out, size_t out_size) {
    if (path == nullptr || out == nullptr || out_size == 0) {
        return path;
    }
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return path;
    }

    char resolved[PATH_MAX];
    const char *absolute = resolve_absolute(path, resolved);
    if (absolute == nullptr) {
        return path;
    }

    char mapped[PATH_MAX];
    if (map_with_config(absolute, *config, mapped, sizeof(mapped))) {
        normalize_path_in_place(mapped);
    } else {
        if (path[0] == '/') {
            return path;
        }
        // 相对路径即使没有命中映射也要解析成绝对路径，execve 依赖这一点
        // 识别“目标已经在虚拟树里”的情况。
        normalize_path_in_place(resolved);
        memcpy(mapped, resolved, strlen(resolved) + 1);
    }

    if (strcmp(mapped, path) == 0) {
        return path;
    }
    const size_t length = strlen(mapped);
    if (length >= out_size) {
        return path;
    }
    memcpy(out, mapped, length + 1);
    return out;
}

bool is_virtual_path_fast(const char *path) {
    const RedirectSnapshot *config = redirect_snapshot();
    return config != nullptr && path_is_virtual(path, *config);
}

bool is_virtual_path(const char *path) {
    return is_virtual_path_fast(path);
}

const char *reverse_redirect_into(const char *path, char *out, size_t out_size) {
    if (path == nullptr || out == nullptr || out_size == 0) {
        return nullptr;
    }
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return nullptr;
    }
    const char *roots[] = {config->internal_prefix, config->external_prefix};
    for (const char *root : roots) {
        if (root[0] == '\0' || strcmp(root, "/") == 0) {
            continue;
        }
        const size_t length = strlen(root);
        if (strncmp(path, root, length) != 0) {
            continue;
        }
        if (path[length] != '\0' && path[length] != '/') {
            continue;
        }
        const char *suffix = path + length;
        if (*suffix == '\0') {
            suffix = "/";
        }
        const size_t suffix_length = strlen(suffix);
        if (suffix_length >= out_size) {
            return nullptr;
        }
        memcpy(out, suffix, suffix_length + 1);
        return out;
    }
    return nullptr;
}

bool reverse_redirect(const char *path, std::string &storage) {
    char reversed[PATH_MAX];
    if (!reverse_redirect_into(path, reversed, sizeof(reversed))) {
        return false;
    }
    storage.assign(reversed);
    return true;
}

AtPath redirect_at_path(int dirfd, const char *pathname) {
    AtPath at;
    at.dirfd = dirfd;
    at.original = pathname;
    if (pathname == nullptr) {
        return at;
    }
    const std::string full = resolve_at_path(dirfd, pathname);
    if (full.empty()) {
        return at;
    }
    const char *mapped = apply_redirect(full.c_str(), at.storage);
    if (mapped != full.c_str()) {
        at.dirfd = AT_FDCWD;
        at.redirected = true;
    }
    return at;
}

}  // namespace box::io
