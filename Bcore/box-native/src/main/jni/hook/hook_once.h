#ifndef BOX_HOOK_HOOK_ONCE_H
#define BOX_HOOK_HOOK_ONCE_H

#include <atomic>

namespace box::hook {

// 「只安装一次」门闩。不能用 std::call_once：安装期间自己可能再次进入 hook
// （Dobby 内部会调 dlsym/sysconf），begin() 必须能区分「正在安装」与「已完成」。
class InstallOnce {
public:
    // 抢占安装权：首个调用者返回 true。
    bool begin() noexcept {
        State expected = State::kIdle;
        return state_.compare_exchange_strong(expected, State::kInstalling,
                                              std::memory_order_acq_rel);
    }

    // 安装结束，无论成败；此后 begin() 恒为 false。
    void finish() noexcept {
        state_.store(State::kDone, std::memory_order_release);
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
