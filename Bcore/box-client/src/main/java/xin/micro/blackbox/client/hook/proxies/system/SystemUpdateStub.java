package xin.micro.blackbox.client.hook.proxies.system;

import android.os.Bundle;
import android.os.ISystemUpdateManager;
import android.os.PersistableBundle;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.system.SystemUpdateStub}.
 *
 * <p>Installs an empty system-update manager only when the ROM does not provide the service.</p>
 */
public class SystemUpdateStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "system_update";

    private static final EmptySystemUpdateManagerImpl sEmpty = new EmptySystemUpdateManagerImpl();

    public SystemUpdateStub() {
        super(sEmpty);
    }

    @Override
    protected Object getWho() {
        return sEmpty;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        if (ServiceManager.checkService != null && ServiceManager.checkService.call(SERVICE_NAME) == null) {
            replaceSystemService(SERVICE_NAME);
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    static class EmptySystemUpdateManagerImpl extends ISystemUpdateManager.Stub {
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
