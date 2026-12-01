#ifndef BOX_HOOK_HOOK_H
#define BOX_HOOK_HOOK_H

#include <atomic>
#include <stddef.h>

#include "dobby.h"

namespace box {

// hook 层：编译期后端策略、原始实现槽、安装入口与 libc 符号安装器。
//
// 策略是编译期常量，运行期没有开关：同一进程只有一套后端库，运行期切换必然出现
// 「一半 hook 走 Dobby、一半走 ShadowHook」的撕裂状态。
class Hook {
public:
    enum class InlineFramework {
        kNone,
        kDobby,
        kShadowhook,
    };

    enum class PltFramework {
        kNone,
        kBytehook,
        kLsplt,
    };

    // kDobby 需 12/16 字节补丁空间；kShadowhook 只写 4 字节但对短函数更安全，island 池有限。
    static constexpr InlineFramework kInlineFramework = InlineFramework::kDobby;

    static constexpr PltFramework kPltFramework = PltFramework::kBytehook;

    // true = 所有已加载 ELF 的 GOT 都改；false = 只改访客 so 的（按 caller 过滤）。
    static constexpr bool kPltScopeAll = true;

    static constexpr size_t kMaxSeen = 512;

    static constexpr bool uses_inline_hook() noexcept {
        return kInlineFramework != InlineFramework::kNone;
    }

    static constexpr bool uses_plt_hook() noexcept {
        return kPltFramework != PltFramework::kNone;
    }

    static constexpr const char *inline_backend_name() noexcept {
        switch (kInlineFramework) {
            case InlineFramework::kDobby:
                return "dobby";
            case InlineFramework::kShadowhook:
                return "shadowhook";
            case InlineFramework::kNone:
                break;
        }
        return "none";
    }

    static constexpr const char *plt_backend_name() noexcept {
        switch (kPltFramework) {
            case PltFramework::kBytehook:
                return "bytehook";
            case PltFramework::kLsplt:
                return "lsplt";
            case PltFramework::kNone:
                break;
        }
        return "none";
    }

    // 被 hook 函数的原始实现。
    //
    // 只存一个地址：拆成「标志 + 指针」会读到标志已置位却拿到空指针。PLT 后端按 ELF
    // 重复发布，故只认第一次写入。用 void* 而非按函数签名特化 —— 槽不需要知道签名，
    // 取用方按自己的 typedef 转回去（见 io/io.h），整个仓库因此只需一份槽实现。
    struct Slot {
        std::atomic<void *> fn{nullptr};
    };

    // 一次性安装闸门。不能用 std::call_once：安装期间会重入 hook（Dobby 内部调
    // dlsym/sysconf），必须区分「正在安装」与「已完成」。
    struct Once {
        static constexpr int kIdle = 0;
        static constexpr int kInstalling = 1;
        static constexpr int kDone = 2;

        bool begin() noexcept {
            int expected = kIdle;
            return state.compare_exchange_strong(expected, kInstalling,
                                                 std::memory_order_acq_rel);
        }

        void finish() noexcept { state.store(kDone, std::memory_order_release); }

        std::atomic<int> state{kIdle};
    };

    // 一次安装请求。
    struct Install {
        const char *symbol = nullptr;    // PLT 腿靠它在调用者 ELF 里定位 GOT 槽
        const char *callee = "libc.so";  // 限定 GOT 槽指向哪个库；nullptr 不限定
        void *target = nullptr;          // 已 dlsym 出来的地址
        dobby_dummy_func_t replacement = nullptr;
        void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
        void *context = nullptr;
        bool force_inline = false;
    };

    // 「装没装上」与「入口是否原始字节」必须分开：否则 PLT 腿会把已跳向替换实现的
    // 入口当原始实现发布。
    enum class InlineOutcome {
        kFailed,          // 没改写成功，入口按原始字节处理
        kInstalled,       // 本次改写成功，原始实现已发布
        kAlreadyHooked,   // 我们的补丁早已在此入口，没有新的原始实现可发布
        kHookedByOther,   // 入口已被别的框架改写，不能当原始实现用
    };

    // 批量安装用的一条符号说明。
    struct Spec {
        const char *symbol = nullptr;
        void (*publish)(dobby_dummy_func_t original, void *context) = nullptr;
        dobby_dummy_func_t replacement = nullptr;
        void *context = nullptr;
        bool force_inline = false;
    };

    // libc（或任意库）符号安装器。非线程安全：由单次安装线程独占。析构不撤销
    // hook，也不 dlclose —— trampoline 必须活到进程结束。
    class Installer {
    public:
        explicit Installer(const char *library = "libc.so");
        ~Installer();

        Installer(const Installer &) = delete;
        Installer &operator=(const Installer &) = delete;

        bool valid() const noexcept { return handle != nullptr; }
        size_t installed() const noexcept { return installed_count; }

        bool hook(const char *name, dobby_dummy_func_t replacement, Slot &slot,
                  bool force_inline = false);
        size_t install(const Spec *specs, size_t count);

    private:
        void *resolve(const char *name);
        bool install_one(const Spec &spec, void *address);

        const char *library = "libc.so";
        void *handle = nullptr;
        void *seen[kMaxSeen] = {};
        size_t seen_count = 0;
        size_t installed_count = 0;
    };

    static void *slot_get(const Slot &slot) noexcept;
    static void *slot_get2(const Slot &first, const Slot &second) noexcept;
    static void slot_publish(Slot &slot, void *fn) noexcept;
    static bool slot_available(const Slot &slot) noexcept;

    // 所有槽共用的发布回调：context 即 Slot 指针，与函数签名无关。
    static void publish_to_slot(dobby_dummy_func_t original, void *context) noexcept;

    static Spec make_spec(const char *symbol, dobby_dummy_func_t replacement, Slot &slot,
                          bool force_inline = false) {
        const Spec spec = {symbol, &Hook::publish_to_slot, replacement, &slot, force_inline};
        return spec;
    }

    // 进程级初始化，幂等。返回值只描述 PLT 腿：没配 PLT 时为 true。
    static bool prepare() noexcept;
    static void log_config() noexcept;

    // true = 入口已被拦住（不代表原始实现已交付）。可并发调用。
    static bool install(const Install &request) noexcept;
};

}  // namespace box

#endif  // BOX_HOOK_HOOK_H
