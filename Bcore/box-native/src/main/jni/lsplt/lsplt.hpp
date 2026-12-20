#pragma once
// Vendored LSPlt 2.1 (LSPosed/LSPlt, LGPL-3.0-or-later), modified.

#include <sys/types.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lsplt {
inline namespace v2 {

struct MapInfo {
    uintptr_t start;
    uintptr_t end;
    uint8_t perms;
    bool is_private;
    uintptr_t offset;
    dev_t dev;
    ino_t inode;
    std::string path;

    [[maybe_unused, gnu::visibility("default")]] static std::vector<MapInfo> Scan(
            std::string_view pid = "self");
};

[[maybe_unused, gnu::visibility("default")]] bool RegisterHook(dev_t dev, ino_t inode,
                                                              std::string_view symbol,
                                                              void *callback, void **backup);

[[maybe_unused, gnu::visibility("default")]] bool RegisterHook(dev_t dev, ino_t inode,
                                                              uintptr_t offset, size_t size,
                                                              std::string_view symbol,
                                                              void *callback, void **backup);

[[maybe_unused, gnu::visibility("default")]] bool CommitHook();

[[maybe_unused, gnu::visibility("default")]] bool InvalidateBackup();
}  // namespace v2
}  // namespace lsplt
