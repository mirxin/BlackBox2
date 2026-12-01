#include "io/io.h"

#include <string.h>

#include "common/util.h"

// guest → 真实路径映射（纯函数）。与 PathRedirect.java 一一对应，必须同步修改。

namespace box {
namespace {

constexpr const char kVirtualMarker[] = "/xin.micro.blackboxa64/virtual";
constexpr const char kVirtualFilesMarker[] = "/xin.micro.blackboxa64/files/virtual";
constexpr const char kDataData[] = "/data/data";
constexpr const char kDataUser[] = "/data/user";
constexpr const char kDataUserDe[] = "/data/user_de";
constexpr const char kDataApp[] = "/data/app";
constexpr const char kDataMisc[] = "/data/misc";
constexpr const char kDataAppTmp[] = "/data/app/~~";
constexpr const char kStorageEmulated[] = "/storage/emulated";
constexpr const char kStorageEmulatedSlash[] = "/storage/emulated/";
constexpr const char kDataUserSlash[] = "/data/user/";
constexpr const char kDataUserDeSlash[] = "/data/user_de/";
constexpr const char kRoot[] = "/";

const char *const kExternalAliases[] = {
        "/sdcard",
        "/mnt/sdcard",
        "/storage/self/primary",
        "/storage/emulated/legacy",
};

// root 为空或 "/" 时视为「没有这一侧」，任何路径都不算在它下面。
bool root_usable(const char *root) {
    return root != nullptr && root[0] != '\0' && strcmp(root, kRoot) != 0;
}

bool has_boundary(const char *path, const char *prefix) {
    const size_t length = strlen(prefix);
    if (strncmp(path, prefix, length) != 0) {
        return false;
    }
    return path[length] == '\0' || path[length] == '/';
}

bool strictly_under(const char *path, const char *root) {
    if (!root_usable(root)) {
        return false;
    }
    const size_t length = strlen(root);
    return strncmp(path, root, length) == 0 && path[length] == '/';
}

bool under_or_equal(const char *path, const char *root) {
    if (!root_usable(root)) {
        return false;
    }
    return has_boundary(path, root);
}

// prefix 后面必须是 uid 数字，且数字后是串尾或 '/'；返回数字串末尾，否则 nullptr。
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
    const char *name = Util::base_name(path);
    if (strcmp(name, "base.apk") == 0) {
        return true;
    }
    const size_t length = strlen(name);
    return strncmp(name, "split_", 6) == 0 && length > 10 &&
           strcmp(name + length - 4, ".apk") == 0;
}

// APK-oat 走真实路径：ART 由 dex_location 推导 <apk>/oat/<isa>/<base>.odex，映射进虚拟树会 ENOENT 并丢 vdex。
bool is_real_oat_path(const char *path) {
    constexpr size_t kPrefixLength = sizeof(kDataAppTmp) - 1;
    if (strncmp(path, kDataAppTmp, kPrefixLength) != 0) {
        return false;
    }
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

const char *alias_suffix(const char *path, const char *alias) {
    const size_t length = strlen(alias);
    if (strncmp(path, alias, length) != 0) {
        return nullptr;
    }
    return path[length] == '\0' || path[length] == '/' ? path + length : nullptr;
}

// 宿主自己的目录保持真实：虚拟根就坐落在宿主数据目录下。
bool belongs_to_host(const char *path, const char *host_package) {
    if (host_package == nullptr || host_package[0] == '\0') {
        return false;
    }
    const size_t package_length = strlen(host_package);
    const size_t data_data_length = sizeof(kDataData) - 1;
    if (strncmp(path, kDataData, data_data_length) == 0 &&
        path[data_data_length] == '/') {
        const char *rest = path + data_data_length + 1;
        return strncmp(rest, host_package, package_length) == 0 &&
               (rest[package_length] == '\0' || rest[package_length] == '/');
    }

    const char *suffix = uid_end(path, kDataUserSlash);
    if (suffix == nullptr) {
        suffix = uid_end(path, kDataUserDeSlash);
    }
    if (suffix == nullptr || *suffix != '/') {
        return false;
    }
    const char *rest = suffix + 1;
    return strncmp(rest, host_package, package_length) == 0 &&
           (rest[package_length] == '\0' || rest[package_length] == '/');
}

// 命中 root 时把 root 之后的部分写进 out（root 本身换成 "/"）；未命中返回 nullptr。
const char *reverse_under_root(const char *path, const char *root, char *out,
                               size_t out_size) {
    if (!under_or_equal(path, root)) {
        return nullptr;
    }
    const char *suffix = path + strlen(root);
    if (*suffix == '\0') {
        suffix = kRoot;
    }
    const size_t suffix_length = strlen(suffix);
    if (suffix_length >= out_size) {
        return nullptr;
    }
    memcpy(out, suffix, suffix_length + 1);
    return out;
}

}  // namespace

bool Io::map_guest_path(const char *path, const RedirectSnapshot &config, char *out,
                        size_t out_size) {
    if (path == nullptr || path[0] != '/' || out == nullptr || out_size == 0) {
        return false;
    }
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
    if (strncmp(path, kDataAppTmp, sizeof(kDataAppTmp) - 1) == 0 &&
        (is_real_apk_name(path) || is_real_oat_path(path))) {
        return false;
    }

    const bool has_internal = root_usable(config.internal_prefix);
    const bool has_external = root_usable(config.external_prefix);
    if (!has_internal && !has_external) {
        return false;
    }

    FixedBuffer sink(out, out_size);

    if (has_internal && (uid_end(path, kDataUserSlash) != nullptr ||
                         uid_end(path, kDataUserDeSlash) != nullptr)) {
        sink.append(config.internal_prefix);
        sink.append(path);
    } else if (has_internal &&
               (strcmp(path, kDataUser) == 0 || strcmp(path, kDataUserDe) == 0)) {
        sink.append(config.internal_prefix);
        sink.append(path);
    } else if (has_internal && has_boundary(path, kDataData)) {
        sink.append(config.internal_prefix);
        sink.append(kDataUser);
        sink.append(kRoot);
        sink.append_decimal(config.user_id);
        sink.append(path + sizeof(kDataData) - 1);
    } else if (has_internal && (has_boundary(path, kDataApp) ||
                                has_boundary(path, kDataMisc))) {
        sink.append(config.internal_prefix);
        sink.append(path);
    } else if (has_external) {
        for (size_t i = 0; i < sizeof(kExternalAliases) / sizeof(kExternalAliases[0]);
             ++i) {
            const char *suffix = alias_suffix(path, kExternalAliases[i]);
            if (suffix == nullptr) {
                continue;
            }
            sink.append(config.external_prefix);
            sink.append(kStorageEmulated);
            sink.append(kRoot);
            sink.append_decimal(config.user_id);
            sink.append(suffix);
            break;
        }
        if (!sink.ok) {
            return false;
        }
        if (sink.length == 0 && strcmp(path, kStorageEmulated) == 0) {
            sink.append(config.external_prefix);
            sink.append(path);
        }
        if (sink.length == 0 && uid_end(path, kStorageEmulatedSlash) != nullptr) {
            sink.append(config.external_prefix);
            sink.append(path);
        }
    }
    return sink.ok && sink.length != 0;
}

bool Io::path_is_virtual_under(const char *path, const RedirectSnapshot &config) {
    if (path == nullptr) {
        return false;
    }
    return under_or_equal(path, config.internal_prefix) ||
           under_or_equal(path, config.external_prefix);
}

const char *Io::reverse_map_path(const char *path, const RedirectSnapshot &config,
                                 char *out, size_t out_size) {
    if (path == nullptr || out == nullptr || out_size == 0) {
        return nullptr;
    }
    const char *result = reverse_under_root(path, config.internal_prefix, out, out_size);
    if (result != nullptr) {
        return result;
    }
    return reverse_under_root(path, config.external_prefix, out, out_size);
}

}  // namespace box
