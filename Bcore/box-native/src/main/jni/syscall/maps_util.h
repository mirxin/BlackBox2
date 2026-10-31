#ifndef BOX_SYSCALL_MAPS_UTIL_H
#define BOX_SYSCALL_MAPS_UTIL_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>

// /proc/self/maps 解析与路径判定。
//
// 这一层只处理“当前进程的映射长什么样”，不涉及 syscall 指令扫描：
//   - maps 逐行遍历（本模块路径判定与区间查询唯一的 maps 读入口，raw syscall）；
//   - 系统库 / 应用 so 的路径判定；
//   - 区间权限查询（mprotect 前后判断目标是否可读可执行）。
//
// 依赖约束：本文件与 maps_util.cpp 不允许依赖 syscall_scan / syscall_hook，
// 避免扫描逻辑与加载监听互相引用。
namespace box::syscall_hook
{

    // /proc/self/maps 中的一行（只保留本模块需要的字段）。
    struct MapsEntry
    {
        uintptr_t start = 0;
        uintptr_t end = 0;
        uint64_t offset = 0;
        char perm[8] = {};
        char path[PATH_MAX] = {};
    };

    // 逐行遍历 /proc/self/maps；fn 返回 false 时提前结束遍历。
    // 返回 false 仅表示 /proc/self/maps 打不开（此时 fn 不会被调用）。
    bool for_each_maps_entry(const std::function<bool(const MapsEntry &)> &fn);

    const char *basename_of(const char *path);

    bool path_ends_with(const char *value, const char *suffix);

    // 去掉 maps 路径末尾的 " (deleted)" 后缀。
    std::string strip_deleted_suffix(const char *path);

    // 是否是共享库文件名（foo.so / foo.so.1）。
    // 用于排除 .apk / .oat / .vdex / .jar 等同样会被 mmap 的文件。
    bool path_has_shared_object_suffix(const char *path);

    // 系统库路径判定：/apex、/system、/vendor、/product、/odm ... 这些目录下的 so
    // 由系统加载，不属于“应用 so”。
    bool is_system_library_path(const char *path);

    // 应用 so 判定：
    //   - 绝对路径，且文件名是共享库；
    //   - 不在系统库目录下；
    //   - 不在本框架自己的目录里（插件缓存 / shim / 虚拟系统镜像，
    //     例如 /virtual/cache/kirito/... 下的插件 so）；
    //   - 不是本框架注入的库（libvmpreload.so 等）。
    bool is_app_so_path(const char *path);

    // dlopen 请求路径的快速过滤。
    //
    // 进程里绝大多数 dlopen 都是系统库、本框架注入的库或自己加载的插件，先按请求
    // 路径挡掉，可以避免每次加载都解析 /proc/self/maps。真正的“应用 so”判定仍以
    // maps 里的映射路径为准（见 is_app_so_path）。
    bool is_worth_scanning(const char *requested_path);

    // 一段内存当前的映射状态。
    struct MemoryRangeState
    {
        bool fully_mapped = false;
        bool all_executable = false;
        bool all_readable = false;
    };

    // 查询 [address, address + length) 的映射状态。
    // 返回 false 表示查询失败（参数非法 / maps 打不开）；
    // 区间中间有空洞时返回 true，但 fully_mapped == false。
    bool query_memory_range(uintptr_t address, size_t length, MemoryRangeState *state);

    // 在 /proc/self/maps 里按 basename 精确查找一个已加载模块，返回它的 load bias
    // （ELF 头所在地址）和真实路径。
    //
    // 只认 file offset 为 0 的映射（即 ELF 头所在的那一页）。
    // 用于解析 dlsym 拿不到的模块（例如不属于任何 namespace global group 的
    // linker 私有符号）：调用方自己读该模块的 .dynsym。
    bool find_mapped_module_base(const char *module_name, uintptr_t *base,
                                 std::string *real_path);

} // namespace box::syscall

#endif // BOX_SYSCALL_MAPS_UTIL_H
