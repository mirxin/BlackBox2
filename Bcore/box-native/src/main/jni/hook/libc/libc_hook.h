#ifndef BOX_HOOK_LIBC_LIBC_HOOK_H
#define BOX_HOOK_LIBC_LIBC_HOOK_H

#include <cstddef>
#include <vector>

#include "dobby.h"
#include "hook/hook_slot.h"

// libc 符号 hook 的公共安装器。
//
// 设计目标：业务模块（io / hide / crc / ...）只描述「哪个 libc 符号、换成哪个实现、
// 原始实现放到哪个槽」，不需要重复处理：
//   - dlopen("libc.so") + dlsym；
//   - 同一地址的别名（arm64 上 stat64/lstat64、creat64、scandir64 等与基础符号同址）
//     的去重 —— 纯 inline 配置下重复补丁必然失败，故按地址去重；有 PLT 腿时别名对应
//     不同的 GOT 槽，必须逐个安装，去重交给 hook_backend 自己的补丁记录；
//   - 函数过短时放弃 inline 补丁，避免写坏相邻函数；
//   - 底层后端的选择 —— 见 hook_config.h：PLT 为主、inline 只为 force_inline 点与
//     PLT 不可用时的整表兜底。
// 具体要 hook 哪些符号属于业务策略，仍留在各业务模块里（io/io_install.cpp、hide/*），
// 本文件只提供可复用的机制。
namespace box::hook::libc {

// 一条 hook 安装请求：符号名 + 替换实现 + 原始实现发布回调。
// 一般不需手工构造，用 make_hook_spec() 把 HookSlot 绑定进来即可。publish 为 nullptr
// 也合法：只安装 hook，调用方自己去拿原始实现（见 hook_raw）。
struct HookSpec {
    const char *symbol = nullptr;
    // 原始实现发布回调。PLT 后端下可能被调用多次（每个被改写的 ELF 一次），故
    // HookSlot::publish 只认第一次。
    void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
    dobby_dummy_func_t replacement = nullptr;
    void *context = nullptr;
    // 强制走 inline 补丁：即使 PLT 腿开着也只用 inline，不装 PLT。
    // 只用于「必须进程级生效」的符号：例如 execve —— 容器启动访客进程由宿主进程发起，
    // 调用点位于系统库里、不经过任何访客 so 的 GOT 槽，PLT 腿拦不到；getdents64 被
    // libc 的 readdir 在内部直接调用，同理。批量表里绝大多数符号不应置位，否则等于
    // 把默认配置（PLT 为主）退化成全量 inline。
    bool force_inline = false;
};

// 把「符号名 -> 替换实现 -> slot」绑定成一条安装请求。
template <typename Fn, typename HookedFn>
HookSpec make_hook_spec(const char *symbol, HookedFn replacement, HookSlot<Fn> &slot,
                        bool force_inline = false) {
    return HookSpec{
        symbol,
        [](dobby_dummy_func_t original, void *context) {
            static_cast<HookSlot<Fn> *>(context)->publish(
                reinterpret_cast<Fn>(original));
        },
        reinterpret_cast<dobby_dummy_func_t>(replacement),
        &slot,
        force_inline,
    };
}

// 面向一个目标库（默认 libc.so）的安装器。
//
// 线程模型：安装器本身不保证线程安全，应由「只安装一次」的安装线程独占使用；
// 安装完成后的原始实现通过 HookSlot 发布，业务线程可并发读取。
// 生命周期：安装器析构不会撤销已安装的 hook —— hook 与进程同生命周期。
class Installer {
public:
    explicit Installer(const char *library = "libc.so");
    ~Installer();

    Installer(const Installer &) = delete;
    Installer &operator=(const Installer &) = delete;

    bool valid() const noexcept { return handle_ != nullptr; }

    // 成功安装的 hook 数量（不含被跳过的项）。
    size_t installed() const noexcept { return installed_; }

    // 解析符号并安装一个 hook，原始实现直接发布到 slot。
    //
    // force_inline 见 HookSpec::force_inline：只有「必须进程级生效」的符号才置位。
    template <typename Fn, typename HookedFn>
    bool hook(const char *name, HookedFn replacement, HookSlot<Fn> &slot,
              bool force_inline = false) {
        const HookSpec spec = make_hook_spec(name, replacement, slot, force_inline);
        return install(&spec, 1) == 1;
    }

    // 解析符号、安装 hook 并把原始实现写入 out（不经过 HookSlot）。
    // 注意：PLT 后端下 out 是 dlsym 的结果，不是「GOT 里的旧值」；此外 PLT 后端会给
    // 同一符号登记长期任务，之后加载的 ELF 还会重复发布，本接口只反映安装当时拿到的值。
    bool hook_raw(const char *name, dobby_dummy_func_t replacement,
                  dobby_dummy_func_t *out, bool force_inline = false);

    // 批量安装一张描述表，返回本次成功安装的数量。
    size_t install(const HookSpec *specs, size_t count);

private:
    // dlsym 的结果。
    // 同地址别名（stat/stat64）的处理分两种情况：
    //   * 纯 inline 配置：inline 补丁改的是函数入口，同一地址补第二次必然失败，故这里
    //     直接把重复的别名判为不可安装；
    //   * 有 PLT 腿：别名在调用者 ELF 里是不同的 GOT 槽，必须逐个安装；inline 侧会不会
    //     重复补由 hook_backend 自己记录（它知道哪个地址真的补成功），本层不再传任何提示。
    struct Resolved {
        void *address = nullptr;  // nullptr 表示不可安装
    };

    Resolved resolve(const char *name);

    bool install_one(const char *symbol, const Resolved &resolved,
                     dobby_dummy_func_t replacement,
                     void (*publish)(dobby_dummy_func_t, void *), void *context,
                     bool force_inline);

    const char *library_ = "libc.so";
    void *handle_ = nullptr;
    std::vector<void *> seen_;
    size_t installed_ = 0;
};

}  // namespace box::hook::libc

#endif  // BOX_HOOK_LIBC_LIBC_HOOK_H
