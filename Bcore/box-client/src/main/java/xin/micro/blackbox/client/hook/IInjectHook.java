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
     * <p>现在实现本接口的只剩「非 Binder 代理」的注入器：{@code HCallbackStub} /
     * {@code AppInstrumentation} / {@code PermissionCacheCompat}，以及
     * {@code LockSettingsStub} / {@code SystemUpdateStub} / {@code WifiScannerStub}
     * 这三个「服务不存在时往 {@code ServiceManager.sCache} 塞真实 Binder 子类」的兜底。
     * Binder 服务的 hook 已经改走 native binder 拦截，在
     * {@code hook/binder/NativeBinderInterceptors} 里按描述符登记，不再实现本接口。</p>
     *
     * <p>默认 false：拿不到服务时这些注入器会自己安全退化，无需逐个覆写。</p>
     */
    default boolean isBadEnv() {
        return false;
    }
}
