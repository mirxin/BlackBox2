package xin.micro.blackbox.client.hook;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public interface IInjectHook {
    void injectHook();

    /**
     * 环境自检。返回 true 表示「当前 ROM 上这套 hook 的前提不成立」。
     *
     * <p>注意 {@link HookManager#injectAll()} 仍然会调用 {@code injectHook()}，这只是让
     * {@link HookManager#checkEnv(Class)} 能重新注入一次并打日志；真正决定是否注入的是各
     * Stub 自己的 {@code getWho()} 是否为空。</p>
     *
     * <p>默认 false：绝大多数 Binder 代理在拿不到服务时会自己退化（见
     * {@code ClassInvocationStub#injectHook}），无需逐个覆写。</p>
     */
    default boolean isBadEnv() {
        return false;
    }
}
