#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hide_policy.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "log.h"

// 策略层的实现刻意保持“零依赖”：只用 getenv / 原子量 / 定长缓冲，不碰 hook、不碰
// 任何系统调用。它会在 preload 构造函数里、以及每次 exec 继承时被调用，任何阻塞或
// 分配失败都不该在这里出现。
namespace box::hide {
namespace {

std::atomic<uint32_t> g_features{kDefaultHideFeatures};

// 名字 <-> 位。顺序即日志里的输出顺序（= 位移）。
struct FeatureName {
    uint32_t bit;
    const char *name;
    // 环境变量里额外接受的别名，逗号分隔（不含主名）。
    const char *aliases;
};

constexpr FeatureName kFeatureNames[] = {
    {kHideMapsFilter, "maps-filter", "maps,mapfilter,filter,hiddenlibs"},
    {kHideMapsMerge, "maps-merge", "merge,coalesce"},
    {kHideMapsCrossProcess, "maps-cross-process", "crossproc,cross"},
    {kHideMemoryReplace, "mem-replace", "mem,memory,anon,memreplace"},
    {kHideProbeModule, "probe-module", "probe,vat"},
    {kHideModuleDisguise, "module-disguise", "disguise,phdr,name"},
    {kHideFakeProp, "fake-prop", "prop,property"},
    {kHideFakeBuild, "fake-build", "build"},
};

char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// 定长的大小写不敏感比较：name 不是以 '\0' 结尾的单段（别名列表里的一段），
// 两边都必须按长度比，不能用 strlen。
bool span_equals_ignoring_case(const char *token, size_t length, const char *name,
                               size_t name_length) {
    if (name_length != length) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        if (to_lower(token[i]) != to_lower(name[i])) {
            return false;
        }
    }
    return true;
}

bool token_equals(const char *token, size_t length, const char *name) {
    return span_equals_ignoring_case(token, length, name, strlen(name));
}

// 别名列表（逗号分隔）里是否含有该 token。
bool alias_list_has(const char *token, size_t length, const char *aliases) {
    if (aliases == nullptr) {
        return false;
    }
    const char *cursor = aliases;
    while (*cursor != '\0') {
        const char *comma = strchr(cursor, ',');
        const size_t item_length =
            comma != nullptr ? static_cast<size_t>(comma - cursor) : strlen(cursor);
        if (span_equals_ignoring_case(token, length, cursor, item_length)) {
            return true;
        }
        if (comma == nullptr) {
            break;
        }
        cursor = comma + 1;
    }
    return false;
}

bool is_separator(char c) {
    return c == ',' || c == ' ' || c == '\t' || c == '+' || c == '|' || c == ';';
}

// 纯十进制 / 0x 十六进制 → 位掩码。允许十进制是为了让 io 模块原样下发。
bool parse_mask(const char *text, size_t length, uint32_t *out) {
    if (length == 0 || out == nullptr) {
        return false;
    }
    bool hex = false;
    size_t index = 0;
    if (length > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        hex = true;
        index = 2;
    }
    uint64_t value = 0;
    for (; index < length; ++index) {
        const char c = text[index];
        uint64_t digit = 0;
        if (c >= '0' && c <= '9') {
            digit = static_cast<uint64_t>(c - '0');
        } else if (hex && c >= 'a' && c <= 'f') {
            digit = static_cast<uint64_t>(c - 'a' + 10);
        } else if (hex && c >= 'A' && c <= 'F') {
            digit = static_cast<uint64_t>(c - 'A' + 10);
        } else {
            return false;
        }
        value = value * (hex ? 16 : 10) + digit;
        if (value > 0xFFFFFFFFull) {
            return false;
        }
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

// 整组语义（all / none / default / minimal）。
bool named_set(const char *token, size_t length, uint32_t *out) {
    if (token_equals(token, length, "all") || token_equals(token, length, "full")) {
        *out = kHideAllFeatures;
        return true;
    }
    if (token_equals(token, length, "none") || token_equals(token, length, "off") ||
        token_equals(token, length, "0")) {
        *out = 0;
        return true;
    }
    if (token_equals(token, length, "default")) {
        *out = kDefaultHideFeatures;
        return true;
    }
    if (token_equals(token, length, "minimal")) {
        *out = kMinimalHideFeatures;
        return true;
    }
    return false;
}

enum class ParseMode {
    kReplace,
    kEnable,
    kDisable,
};

void apply_value(uint32_t value, ParseMode mode, uint32_t *bits) {
    switch (mode) {
        case ParseMode::kReplace:
        case ParseMode::kEnable:
            *bits |= value;
            break;
        case ParseMode::kDisable:
            *bits &= ~value;
            break;
    }
}

// 逐 token 把 spec 应用到 *bits。
//
// REPLACE 语义是“以这个 spec 为准”：处理**第一个** token 之前先把 bits 清零，之后
// 就跟 ENABLE 一样只往上加。清零放在 token 级而不是逐个 token 清零，是为了让一个
// spec 里能同时写组名和追加项（`default,+merge`）。
//
// 只有 REPLACE 会清零；`parse_hide_features()` 用的 ENABLE 是在 base 上叠加，因此
// `BOX_HIDE_OFF=merge` 这类用法不会顺手把其它项抹掉。
bool apply_spec(const char *spec, ParseMode mode, uint32_t *bits) {
    if (spec == nullptr || bits == nullptr) {
        return false;
    }

    bool touched = false;
    bool cleared = false;
    const char *cursor = spec;
    while (*cursor != '\0') {
        while (*cursor != '\0' && is_separator(*cursor)) {
            ++cursor;
        }
        if (*cursor == '\0') {
            break;
        }
        const char *start = cursor;
        while (*cursor != '\0' && !is_separator(*cursor)) {
            ++cursor;
        }
        const char *token = start;
        size_t length = static_cast<size_t>(cursor - start);
        if (length == 0) {
            continue;
        }

        // 允许 "--merge" 这种双横线写法；单个 '-' 前缀表示“反向”。
        if (length >= 2 && token[0] == '-' && token[1] == '-') {
            token += 2;
            length -= 2;
        }

        bool negated = false;
        if (length >= 1 && token[0] == '-') {
            ++token;
            --length;
            negated = true;
        }
        if (length == 0) {
            continue;
        }

        if (mode == ParseMode::kReplace && !cleared) {
            *bits = 0;
        }
        cleared = true;

        // 反向只翻转“加减”的方向，不翻转 REPLACE 的清零行为：`FEATURES=-merge`
        // 应当是“空集里去掉 merge”（= 0），而不是“空集里加上 merge”。
        ParseMode effective = mode;
        if (negated) {
            effective = (mode == ParseMode::kDisable) ? ParseMode::kEnable
                                                      : ParseMode::kDisable;
        }

        uint32_t value = 0;
        if (named_set(token, length, &value)) {
            apply_value(value, effective, bits);
            touched = true;
            continue;
        }

        if (parse_mask(token, length, &value)) {
            apply_value(value, effective, bits);
            touched = true;
            continue;
        }

        bool matched = false;
        for (const FeatureName &feature : kFeatureNames) {
            if (token_equals(token, length, feature.name) ||
                alias_list_has(token, length, feature.aliases)) {
                apply_value(feature.bit, effective, bits);
                matched = true;
                break;
            }
        }
        if (matched) {
            touched = true;
        } else {
            LOGW("hide policy: unknown feature '%.*s' in '%s'; ignored",
                 static_cast<int>(length), token, spec);
        }
    }
    return touched;
}

// 合并与内存替换的唯一合法化：都必须建立在行过滤之上，合并还要求跨进程开关。
// 放在公共出口里，保证环境变量与 JNI 两条设置路径得到完全一致的结果。
uint32_t normalize(uint32_t features) {
    if ((features & kHideMapsFilter) == 0) {
        features &= ~(kHideMapsMerge | kHideMemoryReplace);
    }
    if ((features & kHideMapsMerge) != 0) {
        features |= kHideMapsCrossProcess;
    }
    return features;
}

std::string feature_list(uint32_t features) {
    std::string result;
    for (const FeatureName &feature : kFeatureNames) {
        if ((features & feature.bit) == 0) {
            continue;
        }
        if (!result.empty()) {
            result += ',';
        }
        result += feature.name;
    }
    if (result.empty()) {
        result = "none";
    }
    return result;
}

}  // namespace

void apply_hide_environment() {
    uint32_t features = kDefaultHideFeatures;

    const char *profile = getenv("BOX_HIDE_PROFILE");
    if (profile != nullptr && profile[0] != '\0') {
        uint32_t value = 0;
        if (named_set(profile, strlen(profile), &value)) {
            features = value;
        } else {
            LOGW("hide policy: unknown BOX_HIDE_PROFILE '%s'; keeping default", profile);
        }
    }

    // 三个 spec 都在副本上算，只有真的认出了至少一项才提交：写错一个名字不该
    // 让整个 hide 变成“什么都不做”（那会让注入库重新暴露在 maps 里）。
    // 顺序：FEATURES（完整替换）→ OFF（关）→ ON（开）。
    const auto apply_layer = [&features](const char *name, ParseMode mode) {
        const char *spec = getenv(name);
        if (spec == nullptr || spec[0] == '\0') {
            return;
        }
        uint32_t bits = features;
        if (apply_spec(spec, mode, &bits)) {
            features = bits;
        } else {
            LOGW("hide policy: %s='%s' has no recognized feature; ignored", name, spec);
        }
    };

    apply_layer("BOX_HIDE_FEATURES", ParseMode::kReplace);
    apply_layer("BOX_HIDE_OFF", ParseMode::kDisable);
    apply_layer("BOX_HIDE_ON", ParseMode::kEnable);

    features = normalize(features);
    const uint32_t previous = g_features.exchange(features, std::memory_order_acq_rel);
    if (previous != features) {
        LOGI("hide policy: features 0x%02x (%s)", features,
             feature_list(features).c_str());
    } else {
        LOGD("hide policy: features unchanged 0x%02x (%s)", features,
             feature_list(features).c_str());
    }
}

uint32_t hide_features() {
    return g_features.load(std::memory_order_acquire);
}

void set_hide_features(uint32_t features) {
    const uint32_t value = normalize(features);
    g_features.store(value, std::memory_order_release);
    LOGI("hide policy: features set to 0x%02x (%s)", value,
         feature_list(value).c_str());
}

bool hide_feature_enabled(uint32_t feature) {
    return (g_features.load(std::memory_order_acquire) & feature) != 0;
}

bool parse_hide_features(const char *spec, uint32_t base, uint32_t *out) {
    if (out == nullptr) {
        return false;
    }
    uint32_t bits = base;
    const bool touched = apply_spec(spec, ParseMode::kEnable, &bits);
    *out = normalize(bits);
    return touched;
}

size_t hide_environment_spec(char *buffer, size_t size) {
    if (buffer == nullptr || size == 0) {
        return 0;
    }
    const int written = snprintf(buffer, size, "%u", hide_features());
    if (written <= 0 || static_cast<size_t>(written) >= size) {
        buffer[0] = '\0';
        return 0;
    }
    return static_cast<size_t>(written);
}

std::string hide_features_to_string(uint32_t features) {
    return feature_list(features);
}

const char *hide_feature_name(uint32_t feature) {
    for (const FeatureName &entry : kFeatureNames) {
        if (entry.bit == feature) {
            return entry.name;
        }
    }
    return "none";
}

}  // namespace box::hide
