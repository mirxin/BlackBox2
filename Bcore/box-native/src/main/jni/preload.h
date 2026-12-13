#ifndef BOX_PRELOAD_PRELOAD_H
#define BOX_PRELOAD_PRELOAD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 通用 preload 入口。
//
// 本框架只编译进 libvmpreload.so：宿主的 exec hook 通过 LD_PRELOAD 把它注入访客原生
// 进程，构造函数在 main() 之前触发初始化；宿主进程加载 libvmcore.so 时也会因 DT_NEEDED
// 带进来，再由 JNI 入口显式触发一次。两条路径跑同一份实现。
//
// 模块集合是编译期固定的：各模块只暴露一个无参初始化函数（box_link_preload_init 等），
// 由 box_preload_run() 按代码里的固定顺序直接调用，没有注册表、回调和优先级。
//
// 线程安全：box_preload_run() 幂等，初始化只在首次真正执行。

// 实际执行的模块数量，仅用于日志/调试。
#define BOX_PRELOAD_MODULE_COUNT 5

// 依次执行所有模块的初始化。初始化只发生一次（重复调用返回 0），首次返回模块数量。
int box_preload_run(void);

bool box_preload_is_enabled(void);

// 访客进程的 vpid 通常由宿主通过环境变量传入；进程内没有 ART（ProcessBuilder 起的
// ls/sh/toybox）时这是唯一的身份来源。BOX_PRELOAD_VPID_UNKNOWN 表示还不知道。
#define BOX_PRELOAD_VPID_ENV_NAME "BOX_VPID"
#define BOX_PRELOAD_VPID_UNKNOWN (-1)

#ifdef __cplusplus
}
#endif

#endif  // BOX_PRELOAD_PRELOAD_H
