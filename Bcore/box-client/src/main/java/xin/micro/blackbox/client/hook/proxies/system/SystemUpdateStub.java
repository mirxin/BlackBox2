package xin.micro.blackbox.client.hook.proxies.system;

import android.os.Bundle;
import android.os.IBinder;
import android.os.ISystemUpdateManager;
import android.os.PersistableBundle;

import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.utils.Slog;

/** Installs an empty system_update service only when the ROM has none. */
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
            // must not break HookManager.init()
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
