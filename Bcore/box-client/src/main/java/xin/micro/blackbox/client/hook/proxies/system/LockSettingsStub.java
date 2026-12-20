package xin.micro.blackbox.client.hook.proxies.system;

import android.os.IBinder;

import com.android.internal.widget.ILockSettings;

import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.utils.Slog;

/** Installs an empty lock_settings service only when the ROM has none. */
public final class LockSettingsStub implements IInjectHook {

    private static final String TAG = "LockSettingsStub";
    private static final String SERVICE_NAME = "lock_settings";

    public LockSettingsStub() {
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
            cache.put(SERVICE_NAME, new EmptyLockSettings());
        } catch (Throwable t) {
            // must not break HookManager.init()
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
