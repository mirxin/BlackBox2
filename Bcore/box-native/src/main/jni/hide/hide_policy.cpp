#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "hide_policy.h"

#include <atomic>

#include "log.h"

// 策略层的实现刻意保持“零依赖”：只用原子量，不碰 hook、不碰任何系统调用、不读
// 环境变量。它会在 preload 构造函数里被调用，任何阻塞或分配失败都不该在这里出现。
namespace box::hide {
namespace {

std::atomic<uint32_t> g_features{kDefaultHideFeatures};

// 名字 <-> 位。顺序即日志里的输出顺序（= 位移）。
struct FeatureName {
    uint32_t bit;
    const char *name;
};

constexpr FeatureName kFeatureNames[] = {
    {kHideMapsFilter, "maps-filter"},
    {kHideMapsMerge, "maps-merge"},
    {kHideMapsCrossProcess, "maps-cross-process"},
    {kHideMemoryReplace, "mem-replace"},
    {kHideModuleDisguise, "module-disguise"},
    {kHideFakeProp, "fake-prop"},
    {kHideFakeBuild, "fake-build"},
};

// 合并与内存替换的唯一合法化：都必须建立在行过滤之上，合并还要求跨进程开关。
// 放在公共出口里，保证默认值与 JNI 两条设置路径得到完全一致的结果。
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
    // 只落定编译期默认策略。运行期改动一律走 set_hide_features（JNI native_setHideFeatures，
    // 由宿主 link service 按 vpid 下发），exec 链不再传任何策略位。
    const uint32_t features = normalize(kDefaultHideFeatures);
    g_features.store(features, std::memory_order_release);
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

std::string hide_features_to_string(uint32_t features) {
    return feature_list(features);
}

}  // namespace box::hide
