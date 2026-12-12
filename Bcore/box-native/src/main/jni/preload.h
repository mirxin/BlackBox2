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
// 带进来，再由 JNI 入口显式触发一次。两条路径跑同一份实现，各功能模块只需暴露一个无参
// 回调并在此注册。
//
// 线程安全：box_preload_register_module() 任意线程任意时机可调；box_preload_run() 幂等，
// 回调只在首次真正执行。

// 注册模块初始化回调的优先级（数值越小越先执行）。未注册优先级时用 BOX_PRELOAD_PRIORITY_DEFAULT。
#define BOX_PRELOAD_PRIORITY_DEFAULT 100
#define BOX_PRELOAD_PRIORITY_LINK 0
#define BOX_PRELOAD_PRIORITY_HIDE 100
#define BOX_PRELOAD_PRIORITY_IO 200
#define BOX_PRELOAD_PRIORITY_SYSCALL 300
#define BOX_PRELOAD_PRIORITY_CRC 400

typedef void (*box_preload_init_callback_t)(void);

// name 仅用于日志；重复注册同名模块会用新回调覆盖旧回调并保持原优先级。
void box_preload_register_module(const char *name, box_preload_init_callback_t callback,
                                 int priority);

// 依次执行所有已注册的模块初始化。首次调用返回执行的回调数量，重复调用返回 0。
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
