#ifndef BOX_SYSCALL_PATCH_LOCK_H
#define BOX_SYSCALL_PATCH_LOCK_H

#include <mutex>

// Dobby 的 DobbyInstrument 共用一套全局执行内存管理（代码页池 + 页表改写），
// 并没有对外承诺线程安全。本模块里至少有两类线程会同时调用它：
//
//   - 加载线程：给 dlopen / android_dlopen_ext 的入口、以及调用方的返回点装观察点；
//   - 后台扫描线程：给已经加载完的 so 里的 svc #0 装观察点。
//
// 两者并发时 Dobby 内部的内存池 / 页表状态会被撕裂，表现出来往往是“补丁写到了
// 别的映射上”“往只读页写入”这类完全对不上号的原生崩溃（例如 tombstone 里
// 栈是 art::jni::LocalReferenceTable::Initialize，写一个刚映射成只读的页）。
// 因此本模块所有 DobbyInstrument 统一经过这里串行化。
//
// 注意：这里只包住 DobbyInstrument 调用本身，不要在持锁期间跑业务回调，
// 否则回调里再次 instrument 会自锁。
namespace box::syscall_hook
{

    inline std::mutex &patch_mutex()
    {
        // 头文件里的 inline 函数 + 函数内 static：整个进程只有一个实例，
        // 且不引入新的 .cpp（CMakeLists 里 syscall 源文件是显式列举的）。
        static std::mutex mutex;
        return mutex;
    }

    class PatchGuard
    {
    public:
        PatchGuard() : lock_(patch_mutex()) {}

        PatchGuard(const PatchGuard &) = delete;
        PatchGuard &operator=(const PatchGuard &) = delete;

    private:
        std::lock_guard<std::mutex> lock_;
    };

} // namespace box::syscall_hook

#endif // BOX_SYSCALL_PATCH_LOCK_H
