#include "libc_hook.h"

#include <dlfcn.h>

#include <atomic>
#include <new>

#include "log.h"

namespace box::hook::libc {
namespace {

// hook_raw 的落点。PLT 后端的长期任务在之后每次加载新 ELF 时还会回调一次，
// 那时原始的 out 指针可能已经失效，因此把「写哪儿」和「写过没有」一起放进
// 一个进程级的小对象里：只保留第一次写入，后续回调直接丢弃。
//
// 回调是在 linker 加载新 ELF 的线程里发生的（每个线程都可能），所以 written
// 必须是原子的 —— 两个线程同时进来写同一个 out，读到的是撕裂的指针。
struct RawSink {
    dobby_dummy_func_t *out = nullptr;
    std::atomic<bool> written{false};
};

void publish_raw(dobby_dummy_func_t original, void *context) {
    auto *sink = static_cast<RawSink *>(context);
    if (sink == nullptr || sink->out == nullptr) {
        return;
    }
    bool expected = false;
    if (sink->written.compare_exchange_strong(expected, true,
                                              std::memory_order_acq_rel)) {
        *sink->out = original;
    }
}

}  // namespace

Installer::Installer(const char *library)
    : library_(library != nullptr ? library : "libc.so") {
    handle_ = dlopen(library_, RTLD_NOW | RTLD_LOCAL);
    if (handle_ == nullptr) {
        LOGE("hook install: dlopen %s failed: %s", library_, dlerror());
    }
}

Installer::~Installer() {
    // 故意不 dlclose：hook 与进程同生命周期，关掉 handle 只会让库被提前卸载时
    // 的静态区更危险。libc 是常驻库，保留引用也不会造成额外内存占用。
}

Installer::Resolved Installer::resolve(const char *name) {
    Resolved resolved;
    if (name == nullptr) {
        return resolved;
    }

    void *target = dlsym(handle_, name);
    if (target == nullptr) {
        LOGW("hook install: dlsym %s failed: %s", name, dlerror());
        return resolved;
    }
    resolved.address = target;

    if constexpr (!uses_plt_hook()) {
        // 纯 inline 后端：inline 补丁改的是函数入口，同一地址只能补一次。
        // arm64 上 *64 变体（stat64/lstat64/creat64/scandir64/...）经常与基础
        // 符号指向同一地址，重复 DobbyHook 会失败，所以这里直接当作不可安装。
        for (const void *address : seen_) {
            if (address == target) {
                return {};
            }
        }
        seen_.push_back(target);
    } else {
        // 有 PLT 腿时不能按地址去重：别名在调用者 ELF 里是不同的 GOT 槽，
        // 跳过就会漏掉一半调用点。这里只标记「inline 已装过」，让 inline 腿
        // 跳过、PLT 腿照装。
        for (const void *address : seen_) {
            if (address == target) {
                resolved.inline_installed = true;
                return resolved;
            }
        }
        seen_.push_back(target);
    }
    return resolved;
}

bool Installer::install_one(const char *symbol, const Resolved &resolved,
                            dobby_dummy_func_t replacement,
                            void (*publish)(dobby_dummy_func_t, void *),
                            void *context, bool force_inline) {
    if (resolved.address == nullptr) {
        return false;
    }
    const HookInstall request{
        symbol,
        library_,
        resolved.address,
        replacement,
        publish,
        context,
        force_inline,
        resolved.inline_installed,
    };
    if (!box::hook::install(request).installed) {
        return false;
    }
    ++installed_;
    return true;
}

bool Installer::hook_raw(const char *name, dobby_dummy_func_t replacement,
                         dobby_dummy_func_t *out, bool force_inline) {
    if (out != nullptr) {
        *out = nullptr;
    }

    const Resolved resolved = resolve(name);
    if (resolved.address == nullptr) {
        return false;
    }

    // sink 故意不释放：PLT 后端的长期任务在之后加载 ELF 时仍会用同一个
    // context 回调，释放它就是 use-after-free。数量上等于 hook_raw 的调用
    // 次数（个位数），可以接受。
    //
    // 不用聚合初始化：RawSink 里有 std::atomic<bool>，逐成员赋值更不容易被
    // 编译器按「非平凡类型」拒绝。
    auto *sink = new (std::nothrow) RawSink();
    if (sink == nullptr) {
        LOGE("hook install: out of memory for %s", name);
        return false;
    }
    sink->out = out;

    const HookInstall request{
        name,
        library_,
        resolved.address,
        replacement,
        &publish_raw,
        sink,
        force_inline,
        resolved.inline_installed,
    };
    if (!box::hook::install(request).installed) {
        // 安装失败后这条 sink 不会再被回调，可以放掉。
        delete sink;
        return false;
    }
    ++installed_;
    return true;
}

size_t Installer::install(const HookSpec *specs, size_t count) {
    if (!valid() || specs == nullptr) {
        return 0;
    }

    size_t installed_now = 0;
    for (size_t i = 0; i < count; ++i) {
        const HookSpec &spec = specs[i];
        const Resolved resolved = resolve(spec.symbol);
        if (install_one(spec.symbol, resolved, spec.replacement, spec.publish,
                        spec.context, spec.force_inline)) {
            ++installed_now;
        }
    }
    return installed_now;
}

}  // namespace box::hook::libc
