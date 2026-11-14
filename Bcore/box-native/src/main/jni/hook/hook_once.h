#ifndef BOX_HOOK_HOOK_ONCE_H
#define BOX_HOOK_HOOK_ONCE_H

#include <atomic>

namespace box::hook {

// 不能用 std::call_once：安装期间会重入 hook（Dobby 内部调 dlsym/sysconf），必须区分「正在安装」与「已完成」。
class InstallOnce {
public:
    bool begin() noexcept {
        State expected = State::kIdle;
        return state_.compare_exchange_strong(expected, State::kInstalling,
                                              std::memory_order_acq_rel);
    }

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
