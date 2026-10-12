#ifndef BOX_HIDE_FAKE_BUILD_H
#define BOX_HIDE_FAKE_BUILD_H

#include <jni.h>

// android.os.Build.* 伪造模块（fake_build）。
//
// android.os.Build 的 BRAND / MODEL / DEVICE 等字段是 static final String，
// 在类初始化时由 SystemProperties 填充。native 侧通过 JNI 直接
// SetStaticObjectField 覆写这些字段：
//   - 不受 final 限制（JNI 规范允许写 final 字段）；
//   - 不需要反射，也就绕开了 API 28+ 的 hidden API 限制；
//   - 对已经成为 compile-time constant 的字段无效（本表均为运行时取值，不适用）。
//
// 必须在 ART 已启动的 Java 进程里、从 JNI 入口调用。
namespace box::hide {

// 覆写内置的 Build 字段表。返回 true 表示所有字段都已成功写入。
bool apply_fake_build(JNIEnv *env);

}  // namespace box::hide

#endif  // BOX_HIDE_FAKE_BUILD_H
