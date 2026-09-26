#pragma once

#include <jni.h>
#include <cstddef>

#include <functional>
#include <string>

#include <lsplant.hpp>  // 你项目中 lsplant 的头

namespace lsplant_helper {

// Inline hooker / unhooker 类型
using InlineHooker = void *(*)(void *target, void *replacement);
using InlineUnhooker = bool (*)(void *target);

// 构造 lsplant::InitInfo（含 art 符号解析、inline hooker、unhooker）
lsplant::InitInfo MakeInitInfo(
    InlineHooker inline_hooker,
    InlineUnhooker inline_unhooker,
    const char *generated_class_name = "LsplantGenerated",
    const char *generated_source_name = "LsplantGeneratedSource");

// 直接用当前进程的 libart 初始化 LSPlant（会调用 MakeInitInfo 并执行 lsplant::Init）
bool Init(JNIEnv *env,
          InlineHooker inline_hooker,
          InlineUnhooker inline_unhooker,
          const char *generated_class_name = "LsplantGenerated",
          const char *generated_source_name = "LsplantGeneratedSource");

// 清除 libart 符号缓存（调试/重载场景使用）
void ClearArtCache();

}  // namespace lsplant_helper