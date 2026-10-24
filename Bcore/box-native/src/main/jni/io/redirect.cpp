#include "redirect.h"

#include <string.h>

#include <atomic>
#include <mutex>

#include "path_util.h"
#include "syscall_util.h"

namespace box::io {
namespace {

std::mutex g_config_mutex;
RedirectConfig g_config;

// 无锁快照：set_* 时整体复制并原子发布，hook（可能身处 vfork 子进程）只做原子读。
std::atomic<const RedirectSnapshot *> g_snapshot{nullptr};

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

// 把配置复制进定长缓冲区（去掉尾部 '/'，避免拼接出 "//"）。
void copy_trimmed(const std::string &source, char *destination, size_t capacity) {
    if (capacity == 0) {
        return;
    }
    size_t length = source.size();
    if (length >= capacity) {
        length = capacity - 1;
    }
    memcpy(destination, source.data(), length);
    destination[length] = '\0';
    while (length > 0 && destination[length - 1] == '/') {
        destination[--length] = '\0';
    }
}

void publish_snapshot_locked() {
    auto *snapshot = new RedirectSnapshot();
    snapshot->user_id = g_config.user_id < 0 ? 0 : g_config.user_id;
    copy_trimmed(g_config.internal_prefix, snapshot->internal_prefix,
                 sizeof(snapshot->internal_prefix));
    copy_trimmed(g_config.external_prefix, snapshot->external_prefix,
                 sizeof(snapshot->external_prefix));
    copy_trimmed(g_config.host_package, snapshot->host_package,
                 sizeof(snapshot->host_package));
    // 旧快照故意不释放：读方（可能正身处 vfork 子进程）会无限期持有裸指针，
    // 而 set_* 的调用次数极少，泄漏有界。
    g_snapshot.store(snapshot, std::memory_order_release);
}

// ---- 下面是无分配版的字符串工具，只用于 exec 路径 ----

// 定长写入器：越界即失败，绝不写穿缓冲区。
struct BufferWriter {
    char *buffer;
    size_t capacity;
    size_t length = 0;
    bool ok = true;

    bool append(const char *text) {
        return text != nullptr && append(text, strlen(text));
    }

    bool append(const char *text, size_t count) {
        if (!ok) {
            return false;
        }
        if (length + count + 1 > capacity) {
            ok = false;
            return false;
        }
        memcpy(buffer + length, text, count);
        length += count;
        buffer[length] = '\0';
        return true;
    }

    bool append_char(char value) {
        return append(&value, 1);
    }
};

void format_decimal(int value, char *out, size_t capacity) {
    if (capacity == 0) {
        return;
    }
    if (value < 0) {
        value = 0;
    }
    char digits[16];
    size_t count = 0;
    do {
        digits[count++] = static_cast<char>('0' + value % 10);
        value /= 10;
    } while (value > 0 && count < sizeof(digits));

    size_t written = 0;
    while (count > 0 && written + 1 < capacity) {
        out[written++] = digits[--count];
    }
    out[written] = '\0';
}

bool is_digits_range(const char *text, size_t length) {
    if (length == 0) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        if (text[i] < '0' || text[i] > '9') {
            return false;
        }
    }
    return true;
}

// path 是否等于 prefix 或位于 prefix 之下（边界必须是 '/'）。
bool c_has_prefix(const char *path, const char *prefix, size_t prefix_length) {
    if (prefix_length == 0 || strncmp(path, prefix, prefix_length) != 0) {
        return false;
    }
    return path[prefix_length] == '\0' || path[prefix_length] == '/';
}

// path 是否严格位于 root 之下（root 自身不算）。
bool c_strictly_under(const char *path, const char *root, size_t root_length) {
    if (root_length == 0 || strncmp(path, root, root_length) != 0) {
        return false;
    }
    return path[root_length] == '/';
}

// 路径是否属于给定包名的私有目录（/data/data/<pkg>、/data/user[_de]/<uid>/<pkg>）。
bool c_path_belongs_to_package(const char *path, const char *package) {
    if (package == nullptr || package[0] == '\0') {
        return false;
    }

    const char *suffix = nullptr;
    static const char kDataData[] = "/data/data/";
    if (strncmp(path, kDataData, sizeof(kDataData) - 1) == 0) {
        suffix = path + (sizeof(kDataData) - 1);
    } else {
        static const char *const kUserRoots[] = {"/data/user/", "/data/user_de/"};
        for (const char *root : kUserRoots) {
            const size_t root_length = strlen(root);
            if (strncmp(path, root, root_length) != 0) {
                continue;
            }
            const char *cursor = path + root_length;
            const char *slash = strchr(cursor, '/');
            if (slash == nullptr) {
                return false;  // 只有 uid，没有包名段
            }
            if (!is_digits_range(cursor, static_cast<size_t>(slash - cursor))) {
                return false;
            }
            suffix = slash + 1;
            break;
        }
    }
    if (suffix == nullptr) {
        return false;
    }

    const size_t package_length = strlen(package);
    if (strncmp(suffix, package, package_length) != 0) {
        return false;
    }
    return suffix[package_length] == '\0' || suffix[package_length] == '/';
}

// /data/app/~~**/ 下必须按真实路径打开的安装包：base.apk 与 split_*.apk。
bool c_is_real_apk_name(const char *path) {
    const char *slash = strrchr(path, '/');
    if (slash == nullptr) {
        return false;
    }
    const char *name = slash + 1;
    if (strcmp(name, "base.apk") == 0) {
        return true;
    }
    const size_t length = strlen(name);
    return length > 10 && strncmp(name, "split_", 6) == 0 &&
           strcmp(name + length - 4, ".apk") == 0;
}

// 原地归一化：折叠重复 '/'、去掉 "."、按内核语义消解 ".."。
void normalize_in_place(char *buffer) {
    const bool absolute = (buffer[0] == '/');
    char *out = buffer;
    if (absolute) {
        *out++ = '/';
    }

    char *read = buffer;
    while (*read == '/') {
        ++read;
    }

    while (*read != '\0') {
        const char *start = read;
        while (*read != '\0' && *read != '/') {
            ++read;
        }
        const size_t length = static_cast<size_t>(read - start);
        while (*read == '/') {
            ++read;
        }

        if (length == 1 && start[0] == '.') {
            continue;
        }
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            const char *limit = buffer + (absolute ? 1 : 0);
            if (out > limit) {
                while (out > limit && out[-1] != '/') {
                    --out;
                }
                if (out > limit) {
                    --out;  // 连同分隔符一起回退，下一次追加会重新补上
                }
            }
            continue;
        }
        if (out > buffer + (absolute ? 1 : 0) && out[-1] != '/') {
            *out++ = '/';
        }
        memmove(out, start, length);
        out += length;
    }

    if (out == buffer && absolute) {
        *out++ = '/';
    }
    *out = '\0';
}

}  // namespace

void set_redirect_user_id(int user_id) {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.user_id = user_id < 0 ? 0 : user_id;
    publish_snapshot_locked();
}

void set_internal_directory_prefix(const char *prefix) {
    if (prefix == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.internal_prefix = prefix;
    publish_snapshot_locked();
}

void set_external_directory_prefix(const char *prefix) {
    if (prefix == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.external_prefix = prefix;
    publish_snapshot_locked();
}

void set_host_package_name(const char *package_name) {
    if (package_name == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_config_mutex);
    g_config.host_package = package_name;
    publish_snapshot_locked();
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

    if (raw.rfind("/data/app/", 0) == 0) {
        return false;
    }

    // 放行
    if (has_path_prefix(raw, "/data/resource-cache")) {
        return false;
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

// ============ 无分配 / 无锁版本（execve hook 专用） ============

const RedirectSnapshot *redirect_snapshot() {
    return g_snapshot.load(std::memory_order_acquire);
}

void refresh_redirect_snapshot() {
    std::lock_guard<std::mutex> lock(g_config_mutex);
    publish_snapshot_locked();
}

bool map_redirect_path_into(const char *path, char *out, size_t capacity) {
    if (path == nullptr || path[0] == '\0' || out == nullptr || capacity == 0) {
        return false;
    }

    if (strstr(path, kVirtualMarker) != nullptr ||
        strstr(path, kVirtualMarker2) != nullptr) {
        return false;
    }

    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return false;
    }

    const char *in_v = config->internal_prefix;
    const size_t in_length = strlen(in_v);
    const char *ex_v = config->external_prefix;
    const size_t ex_length = strlen(ex_v);

    // 已经在虚拟根之下：绝不二次映射。
    if (c_strictly_under(path, in_v, in_length) ||
        c_strictly_under(path, ex_v, ex_length)) {
        return false;
    }

    // 宿主自身的私有目录永远保持真实路径。
    if (c_path_belongs_to_package(path, config->host_package)) {
        return false;
    }

    BufferWriter writer{out, capacity};

    // /data/user/<uid>/... 与 /data/user_de/<uid>/...：保留调用者指定的 uid。
    {
        static const char *const kUserRoots[] = {"/data/user/", "/data/user_de/"};
        for (const char *root : kUserRoots) {
            const size_t root_length = strlen(root);
            if (in_length == 0 || strncmp(path, root, root_length) != 0) {
                continue;
            }
            const char *tail = path + root_length;
            const char *slash = strchr(tail, '/');
            const char *user_end = slash != nullptr ? slash : tail + strlen(tail);
            if (!is_digits_range(tail, static_cast<size_t>(user_end - tail))) {
                continue;
            }
            writer.append(in_v, in_length);
            writer.append(root, root_length);
            writer.append(tail, static_cast<size_t>(user_end - tail));
            writer.append(user_end);
            return writer.ok;
        }
    }

    // /data/user、/data/user_de 本身也属于虚拟树。
    if ((strcmp(path, "/data/user") == 0 || strcmp(path, "/data/user_de") == 0) &&
        in_length != 0) {
        writer.append(in_v, in_length);
        writer.append(path);
        return writer.ok;
    }

    // /data/data/... 映射到当前虚拟用户的 uid 目录。
    if (c_has_prefix(path, "/data/data", sizeof("/data/data") - 1)) {
        if (in_length == 0) {
            return false;
        }
        char user_id[16];
        format_decimal(config->user_id, user_id, sizeof(user_id));
        writer.append(in_v, in_length);
        writer.append("/data/user/");
        writer.append(user_id);
        writer.append(path + (sizeof("/data/data") - 1));
        return writer.ok;
    }

    // 放行 /data/app/~~**/{base.apk,split_*.apk}，真实 APK 需要按原路径加载。
    if (strncmp(path, "/data/app/~~", sizeof("/data/app/~~") - 1) == 0 &&
        c_is_real_apk_name(path)) {
        return false;
    }

    if (c_has_prefix(path, "/data/app", sizeof("/data/app") - 1)) {
        if (in_length == 0) {
            return false;
        }
        writer.append(in_v, in_length);
        writer.append(path);
        return writer.ok;
    }

    if (c_has_prefix(path, "/data/misc", sizeof("/data/misc") - 1)) {
        if (in_length == 0) {
            return false;
        }
        writer.append(in_v, in_length);
        writer.append(path);
        return writer.ok;
    }

    // 外部存储的各种别名统一映射到 ex_v/storage/emulated/<uid>。
    {
        static const char *const kAliases[] = {
            "/sdcard",
            "/mnt/sdcard",
            "/storage/self/primary",
            "/storage/emulated/legacy",
        };
        for (const char *alias : kAliases) {
            const size_t alias_length = strlen(alias);
            if (ex_length == 0 || !c_has_prefix(path, alias, alias_length)) {
                continue;
            }
            char user_id[16];
            format_decimal(config->user_id, user_id, sizeof(user_id));
            writer.append(ex_v, ex_length);
            writer.append("/storage/emulated/");
            writer.append(user_id);
            writer.append(path + alias_length);
            return writer.ok;
        }
    }

    if (strcmp(path, "/storage/emulated") == 0 && ex_length != 0) {
        writer.append(ex_v, ex_length);
        writer.append(path);
        return writer.ok;
    }

    if (strncmp(path, "/storage/emulated/", sizeof("/storage/emulated/") - 1) == 0) {
        if (ex_length == 0) {
            return false;
        }
        const size_t root_length = sizeof("/storage/emulated/") - 1;
        const char *tail = path + root_length;
        const char *slash = strchr(tail, '/');
        const char *user_end = slash != nullptr ? slash : tail + strlen(tail);
        if (!is_digits_range(tail, static_cast<size_t>(user_end - tail))) {
            return false;
        }
        writer.append(ex_v, ex_length);
        writer.append("/storage/emulated/");
        writer.append(tail, static_cast<size_t>(user_end - tail));
        writer.append(user_end);
        return writer.ok;
    }

    return false;
}

const char *apply_redirect_into(const char *path, char *out, size_t capacity) {
    if (path == nullptr || out == nullptr || capacity < 2) {
        return path;
    }

    // 相对路径先基于 cwd 解析成绝对路径再映射：否则 chdir 到真实目录后，
    // 所有相对路径都会由内核在真实目录里解析，完全绕过虚拟化。
    char resolved[PATH_MAX];
    const char *lookup = path;
    if (path[0] != '/') {
        char cwd[PATH_MAX];
        if (sys_getcwd(cwd, sizeof(cwd)) == nullptr) {
            return path;
        }
        char guest_cwd[PATH_MAX];
        const char *base = reverse_redirect_into(cwd, guest_cwd, sizeof(guest_cwd));

        BufferWriter joined{resolved, sizeof(resolved)};
        if (!joined.append(base) || !joined.append_char('/') ||
            !joined.append(path)) {
            return path;
        }
        lookup = resolved;
    }

    char mapped[PATH_MAX];
    if (!map_redirect_path_into(lookup, mapped, sizeof(mapped))) {
        return path;
    }
    normalize_in_place(mapped);
    if (mapped[0] == '\0') {
        return path;
    }
    if (strcmp(mapped, path) == 0) {
        return path;
    }
    const size_t length = strlen(mapped);
    if (length + 1 > capacity) {
        return path;
    }
    memcpy(out, mapped, length + 1);
    return out;
}

bool is_virtual_path_fast(const char *path) {
    if (path == nullptr || path[0] != '/') {
        return false;
    }
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return false;
    }
    const char *roots[2] = {config->internal_prefix, config->external_prefix};
    for (const char *root : roots) {
        const size_t length = strlen(root);
        if (length == 0 || strcmp(root, "/") == 0) {
            continue;
        }
        if (c_has_prefix(path, root, length)) {
            return true;
        }
    }
    return false;
}

const char *reverse_redirect_into(const char *path, char *out, size_t capacity) {
    if (path == nullptr || out == nullptr || capacity == 0) {
        return path;
    }
    const RedirectSnapshot *config = redirect_snapshot();
    if (config == nullptr) {
        return path;
    }
    const char *roots[2] = {config->internal_prefix, config->external_prefix};
    for (const char *root : roots) {
        const size_t length = strlen(root);
        if (length == 0 || strcmp(root, "/") == 0) {
            continue;
        }
        if (strncmp(path, root, length) != 0 || path[length] != '/') {
            continue;
        }
        const char *rest = path + length;
        const size_t rest_length = strlen(rest);
        if (rest_length + 1 > capacity) {
            return path;
        }
        memcpy(out, rest, rest_length + 1);
        return out;
    }
    return path;
}

}  // namespace box::io

