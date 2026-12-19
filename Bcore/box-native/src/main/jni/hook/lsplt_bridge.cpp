#include "hook/lsplt_bridge.h"

#include <string>
#include <string_view>
#include <vector>

#include <lsplt.hpp>

bool box_lsplt_bridge_scan_maps(box_lsplt_bridge_map_visitor_t visit, void *context) {
    if (visit == nullptr) {
        return false;
    }
    const std::vector<lsplt::MapInfo> maps = lsplt::MapInfo::Scan();
    if (maps.empty()) {
        return false;
    }
    for (const lsplt::MapInfo &entry : maps) {
        if (!visit(entry.dev, entry.inode, entry.start, entry.end,
                   static_cast<unsigned>(entry.perms), entry.is_private,
                   static_cast<uint64_t>(entry.offset), entry.path.c_str(), context)) {
            return true;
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
