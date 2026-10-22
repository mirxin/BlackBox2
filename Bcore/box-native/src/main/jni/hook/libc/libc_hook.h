#ifndef BOX_HOOK_LIBC_LIBC_HOOK_H
#define BOX_HOOK_LIBC_LIBC_HOOK_H

#include <cstddef>
#include <vector>

#include "dobby.h"
#include "hook/hook_slot.h"

// libc 符号 hook 的公共安装器。
//
// 设计目标：业务模块（io / hide / crc / ...）只描述“哪个 libc 符号、换成哪个
// 实现、原始实现放到哪个槽”，不需要重复处理：
//   - dlopen("libc.so") + dlsym；
//   - 同一地址去重（arm64 上 stat64/lstat64、creat64、scandir64 等常与基础符号
//     同地址，重复 DobbyHook 会失败）；
//   - 函数过短时放弃补丁，避免写坏相邻函数；
//   - hook 成功但没有 trampoline 时回滚。
//
// 具体要 hook 哪些符号属于业务策略，仍留在各业务模块里（io/io_install.cpp、
// hide/*），本文件只提供可复用的机制。
namespace box::hook::libc {

// 一条 hook 安装请求：符号名 + 替换实现 + trampoline 发布回调。
//
// 一般不需要手工构造，用 make_hook_spec() 把 HookSlot 绑定进来即可。publish 为
// nullptr 也是合法的：只安装 hook，调用方自己去拿 trampoline（见 hook_raw）。
struct HookSpec {
    const char *symbol = nullptr;
    dobby_dummy_func_t replacement = nullptr;
    void (*publish)(dobby_dummy_func_t trampoline, void *context) = nullptr;
    void *context = nullptr;
};

// 把“符号名 -> replacement -> slot”绑定成一条安装请求。
template <typename Fn, typename HookedFn>
HookSpec make_hook_spec(const char *symbol, HookedFn replacement, HookSlot<Fn> &slot) {
    return HookSpec{
        symbol,
        reinterpret_cast<dobby_dummy_func_t>(replacement),
        [](dobby_dummy_func_t trampoline, void *context) {
            static_cast<HookSlot<Fn> *>(context)->publish(
                reinterpret_cast<Fn>(trampoline));
        },
        &slot,
    };
}

// 面向一个目标库（默认 libc.so）的安装器。
//
// 线程模型：安装器本身不保证线程安全，应由“只安装一次”的安装线程独占使用；
// 安装完成后的 trampoline 通过 HookSlot 发布，业务线程可以并发读取。
// 生命周期：安装器析构不会撤销已安装的 hook —— hook 与进程同生命周期。
class Installer {
public:
    explicit Installer(const char *library = "libc.so");
    ~Installer();

    Installer(const Installer &) = delete;
    Installer &operator=(const Installer &) = delete;

    bool valid() const noexcept { return handle_ != nullptr; }

    // 成功安装的 hook 数量（不含被去重/跳过的项）。
    size_t installed() const noexcept { return installed_; }

    // 解析符号并安装一个 hook，trampoline 直接发布到 slot。
    template <typename Fn, typename HookedFn>
    bool hook(const char *name, HookedFn replacement, HookSlot<Fn> &slot) {
        const HookSpec spec = make_hook_spec(name, replacement, slot);
        return install(&spec, 1) == 1;
    }

    // 解析符号、安装 hook 并把 trampoline 写入 out（不经过 HookSlot）。
    bool hook_raw(const char *name, dobby_dummy_func_t replacement,
                  dobby_dummy_func_t *out);

    // 批量安装一张描述表，返回本次成功安装的数量。
    size_t install(const HookSpec *specs, size_t count);

private:
    // 解析符号；同一地址只处理一次。返回 nullptr 表示不可安装。
    void *resolve_unique(const char *name);

    void *handle_ = nullptr;
    std::vector<void *> seen_;
    size_t installed_ = 0;
};

}  // namespace box::hook::libc

#endif  // BOX_HOOK_LIBC_LIBC_HOOK_H
