#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "memory_hider.h"

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <vector>

#include <sys/mman.h>

namespace box::hide {
namespace {

struct MemoryRegion {
    uintptr_t start;
    size_t length;
    int protection;
};

int get_protection(const char *permissions)
{
    int protection = PROT_NONE;
    if (permissions[0] == 'r') {
        protection |= PROT_READ;
    }
    if (permissions[1] == 'w') {
        protection |= PROT_WRITE;
    }
    if (permissions[2] == 'x') {
        protection |= PROT_EXEC;
    }
    return protection;
}

std::vector<MemoryRegion> find_module_regions(const char *module_absolute_path)
{
    std::vector<MemoryRegion> regions;
    FILE *maps = fopen("/proc/self/maps", "r");
    if (maps == nullptr) {
        return regions;
    }

    char line[8192];
    while (fgets(line, sizeof(line), maps) != nullptr) {
        uintptr_t start = 0;
        uintptr_t end = 0;
        char permissions[5] = {};
        int path_offset = 0;
        if (sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s %*s %*s %*s %n",
                   &start, &end, permissions, &path_offset) < 3 ||
            end <= start || path_offset <= 0) {
            continue;
        }

        char *path = line + path_offset;
        path[strcspn(path, "\r\n")] = '\0';
        if (path[0] != '/' || strcmp(path, module_absolute_path) != 0) {
            continue;
        }

        const int protection = get_protection(permissions);
        if ((protection & PROT_READ) == 0) {
            continue;
        }

        regions.push_back({start, static_cast<size_t>(end - start), protection});
    }

    fclose(maps);
    return regions;
}

bool replace_region(const MemoryRegion &region)
{
    // 必须是 MAP_PRIVATE：这段匿名映射会连 .data/.bss 一起覆盖掉（里面是
    // libc++ 的静态 std::mutex 等对象）。用 MAP_SHARED 时 fork 出来的子进程
    // 和父进程共享同一份物理页，子进程退出执行 __cxa_finalize 销毁静态 mutex
    // 会把“已销毁”写进共享页，父进程再销毁同一个 mutex 就触发 bionic FORTIFY：
    //   FORTIFY: pthread_mutex_destroy called on a destroyed mutex
    //   Fatal signal 6 (SIGABRT) ... __cxa_finalize <- exit
    // 访客 bash 每次命令替换（$(id -u)）都会 fork，于是每个 bash 退出都会
    // SIGABRT（exit 134）。MAP_PRIVATE 的语义是 COW，隐藏路径的效果不变
    // （maps 里同样看不到原来的文件路径）。
    void *replacement = mmap(nullptr, region.length, region.protection | PROT_WRITE,
                             MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
    if (replacement == MAP_FAILED) {
        return false;
    }

    memcpy(replacement, reinterpret_cast<const void *>(region.start), region.length);
    if (mprotect(replacement, region.length, region.protection) != 0) {
        munmap(replacement, region.length);
        return false;
    }

    void *remapped = mremap(replacement, region.length, region.length,
                            MREMAP_FIXED | MREMAP_MAYMOVE,
                            reinterpret_cast<void *>(region.start));
    if (remapped == MAP_FAILED) {
        munmap(replacement, region.length);
        return false;
    }
    return true;
}

}

int replace_module_mappings(const char *module_absolute_path)
{
    if (module_absolute_path == nullptr || module_absolute_path[0] != '/') {
        return 0;
    }

    const std::vector<MemoryRegion> regions = find_module_regions(module_absolute_path);
    int replaced = 0;
    for (const MemoryRegion &region : regions) {
        if (replace_region(region)) {
            ++replaced;
        }
    }
    return replaced;
}

}