#ifndef BOX_HOOK_LSPLT_BRIDGE_H
#define BOX_HOOK_LSPLT_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*box_lsplt_bridge_map_visitor_t)(dev_t dev, ino_t inode, uintptr_t start,
                                               uintptr_t end, unsigned perms,
                                               bool is_private, uint64_t offset,
                                               const char *path, void *context);

bool box_lsplt_bridge_scan_maps(box_lsplt_bridge_map_visitor_t visit, void *context);
bool box_lsplt_bridge_register_hook(dev_t dev, ino_t inode, const char *symbol,
                                    void *replacement);
bool box_lsplt_bridge_commit_hook(void);

#ifdef __cplusplus
}
#endif

#endif  // BOX_HOOK_LSPLT_BRIDGE_H
