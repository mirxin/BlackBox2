#include "redirect_map.h"

#include <string.h>

#include "io_util.h"

// guest 路径 → 真实路径的映射规则，纯函数。
// 与 Bcore/box-share/.../PathRedirect.java 一一对应，两边的分支必须同步修改。
namespace box::io {
namespace {

constexpr const char kVirtualMarker[] = "/xin.micro.blackboxa64/virtual";
constexpr const char kVirtualFilesMarker[] = "/xin.micro.blackboxa64/files/virtual";
constexpr const char kDataData[] = "/data/data";
constexpr const char kDataUser[] = "/data/user";
constexpr const char kDataUserDe[] = "/data/user_de";
constexpr const char kDataApp[] = "/data/app";
constexpr const char kDataMisc[] = "/data/misc";
constexpr const char kStorageEmulated[] = "/storage/emulated";

// 外部存储的旧别名，全部指向 /storage/emulated/<uid>。
const char *const kExternalAliases[] = {
        "/sdcard",
        "/mnt/sdcard",
        "/storage/self/primary",
        "/storage/emulated/legacy",
};

// path 等于 prefix 或以 "prefix/" 开头。
bool has_boundary(const char *path, const char *prefix) {
    const size_t length = strlen(prefix);
    if (strncmp(path, prefix, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}

// 严格位于 root 之下（不含 root 本身）；root 为空或 "/" 时不成立。
bool strictly_under(const char *path, const char *root) {
    if (root == nullptr || root[0] == '\0' || strcmp(root, "/") == 0) {
        return false;
    }
    const size_t length = strlen(root);
    return strncmp(path, root, length) == 0 && path[length] == '/';
}

bool under_or_equal(const char *path, const char *root) {
    if (root == nullptr || root[0] == '\0' || strcmp(root, "/") == 0) {
        return false;
    }
    return has_boundary(path, root);
}

// prefix 后紧跟十进制 uid 时返回 uid 之后的位置，否则 nullptr。
const char *uid_end(const char *path, const char *prefix) {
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

bool is_real_apk_name(const char *path) {
    const char *name = base_name(path);
    if (strcmp(name, "base.apk") == 0) {
        return true;
    }
    const size_t length = strlen(name);
    return strncmp(name, "split_", 6) == 0 && length > 10 &&
           strcmp(name + length - 4, ".apk") == 0;
}

// /data/app/~~<hash>/<包名>-<后缀>/oat 及其下按真实路径打开：ART 由 dex_location 推导出
// <apk目录>/oat/<isa>/<base>.odex，映射进虚拟树只会 ENOENT，进而丢掉已验证的 vdex。
// 与 Java 侧 PathRedirect.isRealOatPath 同步修改。
bool is_real_oat_path(const char *path) {
    constexpr const char kPrefix[] = "/data/app/~~";
    constexpr size_t kPrefixLength = sizeof(kPrefix) - 1;
    if (strncmp(path, kPrefix, kPrefixLength) != 0) {
        return false;
    }
    // 跳过 hash 段与 <包名>-<后缀> 段，第三段必须正好是 "oat"。
    const char *cursor = strchr(path + kPrefixLength, '/');
    if (cursor == nullptr) {
        return false;
    }
    cursor = strchr(cursor + 1, '/');
    if (cursor == nullptr) {
        return false;
    }
    return has_boundary(cursor, "/oat");
}

// alias 命中时返回其后的部分（'\0' 或 '/' 开头），否则 nullptr。
const char *alias_suffix(const char *path, const char *alias) {
    const size_t length = strlen(alias);
    if (strncmp(path, alias, length) != 0) {
        return nullptr;
    }
    return path[length] == '\0' || path[length] == '/' ? path + length : nullptr;
}

// 宿主包自己的目录必须保持真实：虚拟根就坐落在宿主数据目录之下。
bool belongs_to_host(const char *path, const char *host_package) {
    if (host_package == nullptr || host_package[0] == '\0') {
        return false;
    }
    const size_t data_data_length = strlen(kDataData);
    if (strncmp(path, kDataData, data_data_length) == 0 &&
        path[data_data_length] == '/') {
        const char *rest = path + data_data_length + 1;
        const size_t length = strlen(host_package);
        return strncmp(rest, host_package, length) == 0 &&
               (rest[length] == '\0' || rest[length] == '/');
    }

    const char *suffix = uid_end(path, "/data/user/");
    if (suffix == nullptr) {
        suffix = uid_end(path, "/data/user_de/");
    }
    if (suffix == nullptr || *suffix != '/') {
        return false;
    }
    const char *rest = suffix + 1;
    const size_t length = strlen(host_package);
    return strncmp(rest, host_package, length) == 0 &&
           (rest[length] == '\0' || rest[length] == '/');
}

}  // namespace

bool map_guest_path(const char *path, const RedirectSnapshot &config, char *out,
                    size_t out_size) {
    if (path == nullptr || path[0] != '/' || out == nullptr || out_size == 0) {
        return false;
    }
    // 已在虚拟树内 / 已是真实路径 / 属于宿主自己 / 必须按真实路径处理的 APK-oat。
    if (strstr(path, kVirtualMarker) != nullptr ||
        strstr(path, kVirtualFilesMarker) != nullptr) {
        return false;
    }
    if (strictly_under(path, config.internal_prefix) ||
        strictly_under(path, config.external_prefix)) {
        return false;
    }
    if (belongs_to_host(path, config.host_package)) {
        return false;
    }
    if (strncmp(path, "/data/app/~~", 12) == 0 &&
        (is_real_apk_name(path) || is_real_oat_path(path))) {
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
    const size_t data_data_length = strlen(kDataData);

    if (has_internal && (uid_end(path, "/data/user/") != nullptr ||
                         uid_end(path, "/data/user_de/") != nullptr)) {
        // 保留 uid：guest 内部的 /data/user/<uid> 仍是同一棵树。
        sink.append(config.internal_prefix);
        sink.append(path);
    } else if (has_internal &&
               (strcmp(path, kDataUser) == 0 || strcmp(path, kDataUserDe) == 0)) {
        sink.append(config.internal_prefix);
        sink.append(path);
    } else if (has_internal && has_boundary(path, kDataData)) {
        // /data/data/<pkg> → <internal>/data/user/<uid>/<pkg>
        sink.append(config.internal_prefix);
        sink.append(kDataUser);
        sink.append("/");
        sink.append_decimal(config.user_id);
        sink.append(path + data_data_length);
    } else if (has_internal &&
               (has_boundary(path, kDataApp) || has_boundary(path, kDataMisc))) {
        sink.append(config.internal_prefix);
        sink.append(path);
    } else if (has_external) {
        for (const char *alias : kExternalAliases) {
            const char *suffix = alias_suffix(path, alias);
            if (suffix != nullptr) {
                sink.append(config.external_prefix);
                sink.append(kStorageEmulated);
                sink.append("/");
                sink.append_decimal(config.user_id);
                sink.append(suffix);
                break;
            }
        }
        if (!sink.ok) {
            return false;
        }
        if (sink.length == 0 && strcmp(path, kStorageEmulated) == 0) {
            sink.append(config.external_prefix);
            sink.append(path);
        }
        if (sink.length == 0 && uid_end(path, "/storage/emulated/") != nullptr) {
            sink.append(config.external_prefix);
            sink.append(path);
        }
    }
    return sink.ok && sink.length != 0;
}

bool path_is_virtual_under(const char *path, const RedirectSnapshot &config) {
    if (path == nullptr) {
        return false;
    }
    return under_or_equal(path, config.internal_prefix) ||
           under_or_equal(path, config.external_prefix);
}

const char *reverse_map_path(const char *path, const RedirectSnapshot &config, char *out,
                             size_t out_size) {
    if (path == nullptr || out == nullptr || out_size == 0) {
        return nullptr;
    }
    const char *roots[] = {config.internal_prefix, config.external_prefix};
    for (const char *root : roots) {
        if (root[0] == '\0' || strcmp(root, "/") == 0) {
            continue;
        }
        if (!has_boundary(path, root)) {
            continue;
        }
        const char *suffix = path + strlen(root);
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

}  // namespace box::io
