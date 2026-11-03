#pragma once

// Dobby 的补丁串行化。
//
// 背景：Dobby 的全部全局状态都是无锁的 ——
//   - Interceptor::SharedInstance() 是裸指针懒初始化；
//   - Interceptor::entries 是 tinystl::vector，add() 就是 push_back；
//   - MemoryAllocator::SharedAllocator() / NearMemoryAllocator::SharedAllocator()
//     同样是无锁懒初始化；
//   - DobbyCodePatch 改页权限与写字节之间没有任何互斥。
// 多个线程同时下补丁时的现象是「补丁写到别人映射上 / 往只读页写入」，以及
// vector realloc 被并发执行导致的堆块损坏（Scudo: invalid chunk state when
// deallocating address）。
//
// 本项目在 preload 之后确实存在并发调用方：syscall 模块的 loader 监视线程、
// crc 的后台巡检线程、exec-mem 监听线程，以及任何在 preload 期间已经开始运行
// 的 ART / GC / finalizer 线程。
//
// 为什么用 pthread 而不是 std::mutex：Dobby 是独立静态库，不保证链接了 libc++；
// 且这把锁要能在 noexcept 语义的函数里用，不能抛异常。
//
// 为什么是递归锁：持锁期间 DobbyCodePatch 会调 mprotect / sysconf，前者可能正好
// 是我们自己的 inline hook 目标（force_inline 的 mprotect）。那条路径会在同一
// 线程上再次进 DobbyInstrument / DobbyHook。非递归锁在这里是直接死锁，比崩溃更
// 难定位。加锁顺序约定：需要同时拿 syscall 模块的 patch_mutex 与这把锁时，
// **先拿 patch_mutex**（见 syscall/syscall_scan.h），否则两者会反向等待。
#include <pthread.h>

namespace dobby_lock {

inline pthread_mutex_t &patch_mutex() {
#if defined(PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP)
  static pthread_mutex_t mutex = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
#else
  // 个别平台没有 NP 初始化宏：退化成非递归锁，并在文档里要求调用方不要重入。
  static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
#endif
  return mutex;
}

class PatchGuard {
public:
  PatchGuard() { pthread_mutex_lock(&patch_mutex()); }
  ~PatchGuard() { pthread_mutex_unlock(&patch_mutex()); }

  PatchGuard(const PatchGuard &) = delete;
  PatchGuard &operator=(const PatchGuard &) = delete;
};

} // namespace dobby_lock
