#ifndef BOX_HOOK_LIBC_LIBC_HOOK_H
#define BOX_HOOK_LIBC_LIBC_HOOK_H

#include <cstddef>
#include <vector>

#include "dobby.h"
#include "hook/hook_slot.h"

// 公共安装器：dlopen/dlsym、同址别名、后端选择；hook 哪些符号由各模块的表决定（io/io_install.cpp、hide/*）。
namespace box::hook::libc {

struct HookSpec {
    const char *symbol = nullptr;
    // PLT 后端下按 ELF 重复调用。
    void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
    dobby_dummy_func_t replacement = nullptr;
    void *context = nullptr;
    // 即使 PLT 腿开着也只用 inline，用于调用点在系统库内部的符号（execve、getdents64）；批量置位等于全量 inline。
    bool force_inline = false;
};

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

// 非线程安全：由单次安装线程独占。析构不撤销 hook、也不 dlclose。
class Installer {
public:
    explicit Installer(const char *library = "libc.so");
    ~Installer();

    Installer(const Installer &) = delete;
    Installer &operator=(const Installer &) = delete;

    bool valid() const noexcept { return handle_ != nullptr; }

    size_t installed() const noexcept { return installed_; }

    template <typename Fn, typename HookedFn>
    bool hook(const char *name, HookedFn replacement, HookSlot<Fn> &slot,
              bool force_inline = false) {
        const HookSpec spec = make_hook_spec(name, replacement, slot, force_inline);
        return install(&spec, 1) == 1;
    }

    bool hook_raw(const char *name, dobby_dummy_func_t replacement,
                  dobby_dummy_func_t *out, bool force_inline = false);

    size_t install(const HookSpec *specs, size_t count);

private:
    struct Resolved {
        void *address = nullptr;  // nullptr = 不可安装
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
