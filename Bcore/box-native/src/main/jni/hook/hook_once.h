#ifndef BOX_HOOK_HOOK_ONCE_H
#define BOX_HOOK_HOOK_ONCE_H

#include <atomic>

// 可复用的“只安装一次”门闩。
//
// 与 std::call_once 的区别：安装过程可能被任意线程并发触发，且安装线程自己
// 也可能在安装期间再次进入 hook（例如 Dobby 内部调用 dlsym/sysconf）。这里提供
// 显式的 begin/finish，让安装函数可以在失败时仍然结束状态，并且后续调用能区分
// “正在安装”和“已完成”。
namespace box::hook {

class InstallOnce {
public:
    // 抢占安装权。首个调用者返回 true，其余（正在安装 / 已完成）返回 false。
    bool begin() noexcept {
        State expected = State::kIdle;
        return state_.compare_exchange_strong(expected, State::kInstalling,
                                              std::memory_order_acq_rel);
    }

    // 安装结束（无论成功与否）。此后 begin() 永远返回 false。
    void finish() noexcept {
        state_.store(State::kDone, std::memory_order_release);
    }

    bool done() const noexcept {
        return state_.load(std::memory_order_acquire) == State::kDone;
    }

    bool started() const noexcept {
        return state_.load(std::memory_order_acquire) != State::kIdle;
    }

private:
    enum class State {
        kIdle,
        kInstalling,
        kDone,
    };

    std::atomic<State> state_{State::kIdle};
};

}  // namespace box::hook

#endif  // BOX_HOOK_HOOK_ONCE_H
