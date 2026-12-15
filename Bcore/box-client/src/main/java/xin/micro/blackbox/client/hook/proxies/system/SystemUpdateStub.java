package xin.micro.blackbox.client.hook.proxies.system;

import android.os.Bundle;
import android.os.IBinder;
import android.os.ISystemUpdateManager;
import android.os.PersistableBundle;

import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.utils.Slog;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.system.SystemUpdateStub}.
 *
 * <p>Installs an empty system-update manager only when the ROM does not provide the service.</p>
 *
 * <p>迁移说明：按契约 §7.1 改成不继承代理基类的普通类，{@link #inject()} 只在
 * {@code ServiceManager.checkService("system_update") == null} 时把真实 Binder 子类
 * {@link ISystemUpdateManager.Stub} 的匿名实现塞进 {@code ServiceManager.sCache}，
 * 不再产生 {@code java.lang.reflect.Proxy}。{@link IInjectHook} 仅用于留在
 * {@code HookManager.injectors} 里。</p>
 */
public final class SystemUpdateStub implements IInjectHook {

    private static final String TAG = "SystemUpdateStub";
    private static final String SERVICE_NAME = "system_update";

    public SystemUpdateStub() {
    }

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
            cache.put(SERVICE_NAME, new EmptySystemUpdateManagerImpl());
        } catch (Throwable t) {
            Slog.w(TAG, "unable to install empty " + SERVICE_NAME + " service", t);
        }
    }

    @Override
    public void injectHook() {
        inject();
    }

    static final class EmptySystemUpdateManagerImpl extends ISystemUpdateManager.Stub {
        @Override
        public Bundle retrieveSystemUpdateInfo() {
            Bundle info = new Bundle();
            info.putInt("status", 0);
            return info;
        }

        @Override
        public void updateSystemUpdateInfo(PersistableBundle data) {
        }
    }
}
