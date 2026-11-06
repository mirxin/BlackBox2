// vmcore（宿主库：JNI 入口 + lsplant）专用的预编译头。
//
// 与 prefix.h 的唯一区别是多带 <jni.h>。不能直接并进 prefix.h：vmpreload 是
// 纯 native 的 LD_PRELOAD shim，它的 TU 一个都不 include jni.h，把 jni.h 塞进
// 共用 PCH 只是白白拉长 PCH 自身的编译时间。
#include "prefix.h"

#include <jni.h>
