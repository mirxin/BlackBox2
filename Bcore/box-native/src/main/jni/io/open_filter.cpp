#include "open_filter.h"

#include <atomic>

namespace box::io {
namespace {

std::atomic<OpenPathFilter> g_open_path_filter{nullptr};

}  // namespace

void set_open_path_filter(OpenPathFilter filter) {
    g_open_path_filter.store(filter, std::memory_order_release);
}

const char *filter_open_path(const char *path, int flags) {
    if (path == nullptr) {
        return path;
    }
    OpenPathFilter filter = g_open_path_filter.load(std::memory_order_acquire);
    if (filter == nullptr) {
        return path;
    }
    const char *replaced = filter(path, flags);
    return replaced != nullptr ? replaced : path;
}

}  // namespace box::io
