#include "redirect.h"

#include <string.h>

#include <mutex>

#include "path_util.h"

namespace box::io {
namespace {

std::mutex g_config_mutex;
RedirectConfig g_config;

// 已经是虚拟目录的路径不再二次重定向。
constexpr char kVirtualMarker[] = "/xin.micro.blackboxa64/virtual";
constexpr char kVirtualMarker2[] = "/xin.micro.blackboxa64/files/virtual";

std::string trim_trailing_slashes(const std::string &root) {
    std::string normalized = root;
    while (!normalized.empty() && normalized.back() == '/') {
        normalized.pop_back();
    }
    return normalized;
}

bool is_digits(const std::string &value) {
    if (value.empty()) {
        return false;
    }
    for (const char ch : value) {
        if (ch < '0' || ch > '9') {
            return false;
        }
    }
    return true;
}

// path 是否位于 root 之下的子路径（root 自身不算）。
bool is_under_root(const std::string &path, const std::string &root) {
    return !root.empty() && path.size() > root.size() &&
           path.compare(0, root.size(), root) == 0 && path[root.size()] == '/';
}

// path 是否等于 prefix 或位于 prefix 之下。要求边界必须是 '/'，
// 避免 /data/data 误匹配 /data/database、/sdcard 误匹配 /sdcard0。
bool has_path_prefix(const std::string &path, const std::string &prefix) {
    if (prefix.empty() || path.size() < prefix.size()) {
        return false;
    }
    if (path.compare(0, prefix.size(), prefix) != 0) {
        return false;
    }
    return path.size() == prefix.size() || path[prefix.size()] == '/';
}

// prefix 之后的部分（含前导 '/'；正好等于 prefix 时为空串）。
std::string path_suffix(const std::string &path, const std::string &prefix) {
    return path.size() == prefix.size() ? std::string() : path.substr(prefix.size());
}

// /data/user/<uid>/... 与 /data/user_de/<uid>/...：保留调用者指定的 uid。
bool map_data_user_path(const std::string &raw, const std::string &prefix,
                        const std::string &in_v, std::string &mapped) {
    if (in_v.empty() || raw.rfind(prefix, 0) != 0) {
        return false;
    }
    const std::string tail = raw.substr(prefix.size());
    const size_t slash = tail.find('/');
    const std::string user = slash == std::string::npos ? tail : tail.substr(0, slash);
    if (!is_digits(user)) {
        return false;
    }
    const std::string suffix =
        slash == std::string::npos ? std::string() : tail.substr(slash);
    mapped = in_v + prefix + user + suffix;
    return true;
}

// 提取私有数据路径中的包名：
//   /data/data/<pkg>/...            -> <pkg>
//   /data/user/<uid>/<pkg>/...      -> <pkg>
//   /data/user_de/<uid>/<pkg>/...   -> <pkg>
// 不匹配时返回空串。
std::string data_path_package(const std::string &path) {
    static const char kDataData[] = "/data/data/";
    if (path.rfind(kDataData, 0) == 0) {
        const size_t start = strlen(kDataData);
        const size_t slash = path.find('/', start);
        return path.substr(start, slash == std::string::npos ? std::string::npos
                                                             : slash - start);
    }

    static const char *const kUserRoots[] = {"/data/user/", "/data/user_de/"};
    for (const char *root : kUserRoots) {
        const size_t root_len = strlen(root);
        if (path.rfind(root, 0) != 0) {
            continue;
        }
        const size_t user_start = root_len;
        const size_t user_slash = path.find('/', user_start);
        if (user_slash == std::string::npos) {
            return std::string();
        }
        const std::string user = path.substr(user_start, user_slash - user_start);
        if (!is_digits(user)) {
            return std::string();
        }
        const size_t package_start = user_slash + 1;
        const size_t package_slash = path.find('/', package_start);
        return path.substr(package_start,
                           package_slash == std::string::npos
                               ? std::string::npos
                               : package_slash - package_start);
    }
    return std::string();
}

// 外部存储别名：/sdcard、/mnt/sdcard、/storage/self/primary、
// /storage/emulated/legacy 都归一到 ex_v/storage/emulated/<uid>。
bool map_external_alias(const std::string &raw, const std::string &ex_v, int user_id,
                        std::string &mapped) {
    if (ex_v.empty()) {
        return false;
    }
    static const char *const kAliases[] = {
        "/sdcard",
        "/mnt/sdcard",
        "/storage/self/primary",
        "/storage/emulated/legacy",
    };
    for (const char *alias : kAliases) {
        const std::string prefix(alias);
        if (!has_path_prefix(raw, prefix)) {
            continue;
        }
        mapped = ex_v + "/storage/emulated/" + std::to_string(user_id) +
                 path_suffix(raw, prefix);
        return true;
    }
    return false;
}

// /data/app/~~**/ 下必须按真实路径打开的安装包：base.apk，以及 App Bundle 的
// split_*.apk（LoadedApk / ResourcesManager 会按 ApplicationInfo.splitSourceDirs
// 里的真实路径预加载 split）。这类路径被重定向进虚拟树会让预加载失败，
// createPackageContext 直接抛 NameNotFoundException，访客进程 bind 阶段就崩了。
bool is_real_apk_name(const std::string &path) {
    const size_t slash = path.rfind('/');
    if (slash == std::string::npos) {
        return false;
    }
    const std::string name = path.substr(slash + 1);
    if (name == "base.apk") {
        return true;
    }
    return name.size() > 10 && name.compare(0, 6, "split_") == 0 &&
           name.compare(name.size() - 4, 4, ".apk") == 0;
}

}  // namespace

void set_redirect_user_id(int user_id) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.user_id = user_id < 0 ? 0 : user_id;
}

void set_internal_directory_prefix(const char *prefix) {
    if (prefix == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.internal_prefix = prefix;
}

void set_external_directory_prefix(const char *prefix) {
    if (prefix == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.external_prefix = prefix;
}

void set_host_package_name(const char *package_name) {
    if (package_name == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.host_package = package_name;
}

RedirectConfig snapshot_redirect_config() {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    return g_config;
}

bool map_redirect_path(const char *path, std::string &mapped) {
    if (path == nullptr) {
        return false;
    }
    const std::string raw(path);
    if (raw.empty()) {
        return false;
    }

    if (raw.find(kVirtualMarker) != std::string::npos ||
        raw.find(kVirtualMarker2) != std::string::npos) {
        return false;
    }

    const RedirectConfig config = snapshot_redirect_config();
    const std::string in_v = trim_trailing_slashes(config.internal_prefix);
    const std::string ex_v = trim_trailing_slashes(config.external_prefix);
    const int user_id = config.user_id < 0 ? 0 : config.user_id;
    constexpr size_t kNoPos = std::string::npos;

    // 已经在配置好的虚拟根之下：绝不二次映射。
    // 不依赖硬编码 marker，防止 FORTIFY 包装函数二次进入本 hook 时路径被反复加长。
    if (is_under_root(raw, in_v) || is_under_root(raw, ex_v)) {
        return false;
    }

    // 宿主自身的私有目录永远保持真实路径。虚拟根本身就在宿主数据目录里，而且
    // framework / 系统库会用 libc 直接访问这些真实路径（典型：libEGL 的 shader
    // cache 目录由 Java 用裸 mkdir 建在真实路径上，随后 native 用 open 打开）。
    // 一旦把它们重定向进虚拟树，虚拟侧并不存在同名目录，只会得到 ENOENT。
    if (!config.host_package.empty() &&
        data_path_package(raw) == config.host_package) {
        return false;
    }

    // /data/user/<uid>/... 与 /data/user_de/<uid>/... 保留调用者指定的 uid。
    if (map_data_user_path(raw, "/data/user/", in_v, mapped) ||
        map_data_user_path(raw, "/data/user_de/", in_v, mapped)) {
        return true;
    }
    // /data/user、/data/user_de 本身也属于虚拟树。
    if ((raw == "/data/user" || raw == "/data/user_de") && !in_v.empty()) {
        mapped = in_v + raw;
        return true;
    }

    // /data/data/... 映射到当前虚拟用户的 uid 目录。
    if (has_path_prefix(raw, "/data/data")) {
        if (in_v.empty()) {
            return false;
        }
        mapped = in_v + "/data/user/" + std::to_string(user_id) +
                 path_suffix(raw, "/data/data");
        return true;
    }

    // 放行 /data/app/~~**/{base.apk,split_*.apk}，不做重定向（真实 APK 需要按原路径加载）。
    if (raw.rfind("/data/app/~~", 0) == 0 && is_real_apk_name(raw)) {
        return false;
    }

    if (has_path_prefix(raw, "/data/app")) {
        if (in_v.empty()) {
            return false;
        }
        mapped = in_v + "/data/app" + path_suffix(raw, "/data/app");
        return true;
    }

    if (has_path_prefix(raw, "/data/misc")) {
        if (in_v.empty()) {
            return false;
        }
        mapped = in_v + "/data/misc" + path_suffix(raw, "/data/misc");
        return true;
    }

    // 外部存储的各种别名统一映射到 ex_v/storage/emulated/<uid>。
    if (map_external_alias(raw, ex_v, user_id, mapped)) {
        return true;
    }

    if (raw == "/storage/emulated" && !ex_v.empty()) {
        mapped = ex_v + "/storage/emulated";
        return true;
    }

    if (raw.rfind("/storage/emulated/", 0) == 0) {
        if (ex_v.empty()) {
            return false;
        }
        const std::string tail = raw.substr(strlen("/storage/emulated/"));
        const size_t slash = tail.find('/');
        const std::string user = slash == kNoPos ? tail : tail.substr(0, slash);
        if (is_digits(user)) {
            const std::string suffix = slash == kNoPos ? "" : tail.substr(slash);
            mapped = ex_v + "/storage/emulated/" + user + suffix;
            return true;
        }
        return false;
    }

    return false;
}

const char *apply_redirect(const char *path, std::string &storage) {
    if (path == nullptr) {
        return path;
    }

    storage.clear();

    // 相对路径先基于 cwd 解析成绝对路径再映射：否则 chdir 到真实目录后，
    // 所有相对路径都会由内核在真实目录里解析，完全绕过虚拟化。
    const char *lookup = path;
    std::string absolute;
    if (path[0] != '/') {
        absolute = resolve_at_path(AT_FDCWD, path);
        if (absolute.empty()) {
            return path;
        }
        lookup = absolute.c_str();
    }

    std::string mapped;
    if (!map_redirect_path(lookup, mapped)) {
        return path;
    }

    std::string normalized = normalize_path(mapped);
    if (normalized.empty() || normalized == path) {
        return path;
    }

    storage = std::move(normalized);
    return storage.c_str();
}

bool is_virtual_path(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return false;
    }

    const RedirectConfig config = snapshot_redirect_config();
    const std::string roots[2] = {trim_trailing_slashes(config.internal_prefix),
                                  trim_trailing_slashes(config.external_prefix)};
    const std::string raw(path);
    for (const std::string &root : roots) {
        if (root.empty() || root == "/") {
            continue;
        }
        if (has_path_prefix(raw, root)) {
            return true;
        }
    }
    return false;
}

AtPath redirect_at_path(int dirfd, const char *pathname) {
    AtPath result;
    result.dirfd = dirfd;
    result.original = pathname;
    if (pathname == nullptr) {
        return result;
    }

    const std::string full = resolve_at_path(dirfd, pathname);
    if (full.empty()) {
        return result;
    }

    std::string storage;
    const char *mapped = apply_redirect(full.c_str(), storage);
    if (mapped == nullptr || mapped == full.c_str()) {
        return result;
    }

    result.redirected = true;
    result.dirfd = AT_FDCWD;
    result.storage = std::move(storage);
    return result;
}

const char *reverse_redirect(const char *path, std::string &storage) {
    if (path == nullptr) {
        return path;
    }

    const RedirectConfig config = snapshot_redirect_config();
    const std::string roots[2] = {trim_trailing_slashes(config.internal_prefix),
                                  trim_trailing_slashes(config.external_prefix)};

    for (const std::string &root : roots) {
        if (root.empty() || root == "/") {
            continue;
        }
        const size_t root_len = root.size();
        // 必须是 root 之下的子路径（root + '/'），root 自身不做还原。
        if (strncmp(path, root.c_str(), root_len) != 0 || path[root_len] != '/') {
            continue;
        }
        storage.assign(path + root_len);
        return storage.c_str();
    }
    return path;
}

}  // namespace box::io
