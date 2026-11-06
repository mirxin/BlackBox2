// vmpreload / vmcore 的预编译头。
//
// 为什么需要它：本目录 59 个 TU（不含 Dobby）几乎每个都从零开始解析一遍
// libc / NDK / STL 头。ninja 日志里连 hide/map_hider.cpp 这种几百行的文件
// 单次编译都要 8~9s，几乎全是头文件解析的开销 —— 一旦把这些头的解析结果
// 缓存成 PCH，每个 TU 只剩两次内存映射。
//
// 只放「所有 TU 都会用到、且没有副作用」的头。刻意不放：
//   * "log.h" / 本项目自己的头 —— 它们改得频繁，改一次就会让整个 PCH 失效，
//     反而把增量编译拖成全量；
//   * <jni.h> —— 只有 vmcore 需要，放在 prefix_vmcore.h 里。
//
// _GNU_SOURCE：15 个 TU 在文件开头各自 #define 它（syscall/、hide/、crc/），
// 但预编译头是以 -include 注入到 TU 之前解析的：如果 PCH 里没有这个宏，它就会
// 以「非 GNU」模式解析一遍，而 TU 随后又以「GNU」模式重新解析同一批头，
// clang 会判定 PCH 不适用于该 TU 并静默退回逐 TU 解析 —— 于是 PCH 白做。
// 这里统一定义，并配合 CMakeLists.txt 里的
//   target_compile_definitions(vmpreload/vmcore PRIVATE _GNU_SOURCE)
// 保证命令行与 PCH 一致（只给这两个 target，不给 Dobby 子目录）；
// 那 15 处的 #ifndef 守卫会让它们变成空操作。
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

// ---- C / POSIX / bionic ----
#include <cerrno>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

// ---- C++ 标准库 ----
#include <algorithm>
#include <atomic>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
