#ifndef BOX_HOOK_LSPLT_BRIDGE_H
#define BOX_HOOK_LSPLT_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

// LSPlt 的 C 桥。lsplt.hpp 是 C++ 接口（std::vector / std::string_view），只能在
// C++ 翻译单元里用，所以把它收敛成三个 C 可调函数。
//
// 三级函数只被 hook/lsplt_backend.c 调用，不是公共接口。

// 遍历 /proc/self/maps 中 lsplt 认得的映射。visit 返回 false 提前结束。
// 返回 false 表示 maps 打不开。
typedef bool (*box_lsplt_bridge_map_visitor_t)(dev_t dev, ino_t inode, uintptr_t start,
                                               uintptr_t end, unsigned perms,
                                               bool is_private, uint64_t offset,
                                               const char *path, void *context);

bool box_lsplt_bridge_scan_maps(box_lsplt_bridge_map_visitor_t visit, void *context);

// 按 (dev, inode) 登记一条 GOT hook。symbol 按名字查找；replacement 即替换实现。
// 登记进队列后要等 CommitHook 才生效。
bool box_lsplt_bridge_register_hook(dev_t dev, ino_t inode, const char *symbol,
                                    void *replacement);

// 一次性提交队列里的全部登记。失败后队列被丢弃，需要重新登记。
bool box_lsplt_bridge_commit_hook(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HOOK_LSPLT_BRIDGE_H
