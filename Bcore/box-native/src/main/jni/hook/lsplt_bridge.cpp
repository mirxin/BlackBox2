#include "hook/lsplt_bridge.h"

#include <string>
#include <string_view>
#include <vector>

#include <lsplt.hpp>

// LSPlt 的 C++ 桥：唯一直接包含 lsplt.hpp 的翻译单元。
//
// 只做类型搬运，不含任何策略判断 —— 哪些映射值得补、补哪个符号、成败如何降级，全在
// hook/lsplt_backend.c 里。

bool box_lsplt_bridge_scan_maps(box_lsplt_bridge_map_visitor_t visit, void *context) {
    if (visit == nullptr) {
        return false;
    }
    const std::vector<lsplt::MapInfo> maps = lsplt::MapInfo::Scan();
    // Scan() 失败时返回空表，与「maps 打不开」在 C 侧是同一处理（都当没有候选）。
    if (maps.empty()) {
        return false;
    }
    for (const lsplt::MapInfo &entry : maps) {
        if (!visit(entry.dev, entry.inode, entry.start, entry.end,
                   static_cast<unsigned>(entry.perms), entry.is_private,
                   static_cast<uint64_t>(entry.offset), entry.path.c_str(), context)) {
            return true;  // 提前结束不算失败
        }
    }
    return true;
}

bool box_lsplt_bridge_register_hook(dev_t dev, ino_t inode, const char *symbol,
                                   void *replacement) {
    if (symbol == nullptr) {
        return false;
    }
    return lsplt::RegisterHook(dev, inode, std::string_view(symbol), replacement, nullptr);
}

bool box_lsplt_bridge_commit_hook(void) {
    return lsplt::CommitHook();
}
