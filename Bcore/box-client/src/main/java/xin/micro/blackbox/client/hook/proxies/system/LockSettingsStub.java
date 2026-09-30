package xin.micro.blackbox.client.hook.proxies.system;

import com.android.internal.widget.ILockSettings;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.system.LockSettingsStub}.
 *
 * <p>Some ROMs have no {@code lock_settings} service; VirtualBox installs an empty implementation
 * only in that case (when the real service exists it is left untouched). BlackBox can reference the
 * hidden interface directly because {@code android-mirror} ships the matching AIDL.</p>
 */
public class LockSettingsStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "lock_settings";

    private static final EmptyLockSettings sEmpty = new EmptyLockSettings();

    public LockSettingsStub() {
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

    static class EmptyLockSettings extends ILockSettings.Stub {
        @Override
        public void setRecoverySecretTypes(int[] secretTypes) {
        }

        @Override
        public int[] getRecoverySecretTypes() {
            return new int[0];
        }
    }
}
