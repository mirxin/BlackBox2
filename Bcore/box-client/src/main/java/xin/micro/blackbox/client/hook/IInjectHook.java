package xin.micro.blackbox.client.hook;

public interface IInjectHook {
    void injectHook();

    /** 当前 ROM 上 hook 前提不成立时返回 true（HookManager.checkEnv 会重试注入）。 */
    default boolean isBadEnv() {
        return false;
    }
}
