#ifndef BOX_BINDER_BINDER_HOOK_H
#define BOX_BINDER_BINDER_HOOK_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// IPCThreadState::transact 的拦截实现。
//
// 只暴露安装入口：解析 libbinder 的符号、装 inline hook、发布 trampoline。
// 「装没装上」与「原始实现到没到位」是两件事，所以安装成功后再确认槽里有东西。

// 安装。幂等（进程级 once 闸门）。失败返回 false，只打日志不中断调用方。
bool box_binder_hook_install(void);

// 槽里是否已有原始实现（= replacement 可以安全地转发）。
bool box_binder_hook_ready(void);

// 统计快照。任一输出参数可为 NULL。
void box_binder_stats_snapshot(uint64_t *transacts, uint64_t *parsed, uint64_t *matched,
                               uint64_t *intercepted);

#ifdef __cplusplus
}
#endif

#endif  // BOX_BINDER_BINDER_HOOK_H
