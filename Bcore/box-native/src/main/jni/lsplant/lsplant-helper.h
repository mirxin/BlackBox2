#pragma once

#include <jni.h>

namespace box {

// LSPlant 的初始化门面。
//
// 负责从进程里已加载的 libart.so（含 .gnu_debugdata 里的 xz 符号表）解析 ART 符号，
// 把调用方提供的 inline hook 后端组装成 lsplant::InitInfo 并执行 lsplant::Init。
//
// 本目录编译进 vmcore target（prefix_vmcore.h 提供 <jni.h>），不依赖 hook / io / hide /
// syscall / crc / link / config / exec / common 里的任何符号。
class LsplantHelper {
public:
    // 返回原函数地址（同时作为 unhook 的 target），失败返回 nullptr。
    typedef void *(*InlineHooker)(void *target, void *replacement);
    typedef bool (*InlineUnhooker)(void *target);

    // generated_class_name / generated_source_name 不能为空（lsplant 生成的桩类名）。
    static bool Init(JNIEnv *env, InlineHooker inline_hooker, InlineUnhooker inline_unhooker,
                     const char *generated_class_name, const char *generated_source_name);
};

}  // namespace box
