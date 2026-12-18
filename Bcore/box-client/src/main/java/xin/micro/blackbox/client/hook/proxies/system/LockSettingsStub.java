package xin.micro.blackbox.client.hook.proxies.system;

import android.os.IBinder;

import com.android.internal.widget.ILockSettings;

import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.utils.Slog;

/**
 * Some ROMs have no {@code lock_settings} service; VirtualBox installs an empty implementation
 * only in that case (when the real service exists it is left untouched).
 *
 * <p>迁移说明：这属于契约 §7.1 的「服务不存在时注入假实现」。native binder 拦截做不到这件事
 * （服务为 null 时调用方在 {@code transact} 之前就可能 NPE），所以这里不再继承任何代理基类、
 * 也不产生 {@code java.lang.reflect.Proxy}：{@link #inject()} 只在
 * {@code ServiceManager.checkService(name) == null} 时，把一个<b>真实 Binder 子类</b>
 * （{@link ILockSettings.Stub} 的子类，本身就是 {@code android.os.Binder}）塞进
 * {@code ServiceManager.sCache}。</p>
 *
 * <p>{@link IInjectHook} 只是为了让 {@code HookManager.injectors} 仍能持有它；
 * 真正的逻辑在静态入口 {@link #inject()}。</p>
 */
public final class LockSettingsStub implements IInjectHook {

    private static final String TAG = "LockSettingsStub";
    private static final String SERVICE_NAME = "lock_settings";

    public LockSettingsStub() {
    }

    /**
     * 静态入口：供 {@link #injectHook()} 与需要显式注入的调用方使用。
     */
    public static void inject() {
        try {
            if (ServiceManager.checkService == null
                    || ServiceManager.checkService.call(SERVICE_NAME) != null) {
                return;
            }
            Map<String, IBinder> cache = ServiceManager.sCache != null
                    ? ServiceManager.sCache.get() : null;
            if (cache == null) {
                Slog.w(TAG, "ServiceManager.sCache unavailable, cannot install empty "
                        + SERVICE_NAME);
                return;
            }
            cache.put(SERVICE_NAME, new EmptyLockSettings());
        } catch (Throwable t) {
            // 注入失败不能打断 HookManager.init() 的后续流程。
            Slog.w(TAG, "unable to install empty " + SERVICE_NAME + " service", t);
        }
    }

    @Override
    public void injectHook() {
        inject();
    }

    static final class EmptyLockSettings extends ILockSettings.Stub {
        @Override
        public int[] getRecoverySecretTypes() {
            return new int[0];
        }

        @Override
        public void setRecoverySecretTypes(int[] secretTypes) {
        }
    }
}
