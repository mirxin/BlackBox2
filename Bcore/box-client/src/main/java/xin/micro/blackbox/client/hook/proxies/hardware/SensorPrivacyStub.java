package xin.micro.blackbox.client.hook.proxies.hardware;

import android.os.IBinder;

import java.lang.reflect.Method;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;

/**
 * Ported from the upstream snapshot's {@code service/ISensorPrivacyManagerProxy}.
 *
 * <p>Android 12+ added a global "sensor privacy" toggle that can block microphone and camera access
 * for every app. The toggle is a user/host setting; a virtual app must not inherit it, otherwise the
 * guest is denied the mic/camera even though it holds the permission. The {@code sensor_privacy}
 * service is hooked so the guest always sees the toggle as off. The interface is resolved
 * reflectively and the stub is skipped entirely on ROMs without the service.</p>
 */
public class SensorPrivacyStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "sensor_privacy";
    private static final String STUB_CLASS = "android.hardware.ISensorPrivacyManager$Stub";

    public SensorPrivacyStub() {
        super(ServiceManager.getService.call(SERVICE_NAME));
    }

    @Override
    protected Object getWho() {
        IBinder binder = ServiceManager.getService.call(SERVICE_NAME);
        if (binder == null) {
            return null;
        }
        try {
            Class<?> stubClass = Class.forName(STUB_CLASS);
            Method asInterface = stubClass.getMethod("asInterface", IBinder.class);
            return asInterface.invoke(null, binder);
        } catch (Throwable t) {
            return null;
        }
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(SERVICE_NAME);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ResultStaticMethodHook("isSensorPrivacyEnabled", false));
        addMethodHook(new ResultStaticMethodHook("isSensorPrivacyEnabledForUser", false));
        addMethodHook(new ResultStaticMethodHook("isSensorPrivacyEnabledForProfile", false));
        addMethodHook(new ResultStaticMethodHook("isSensorPrivacyEnabledForCurrentUser", false));
        // setSensorPrivacy / setSensorPrivacyForProfile stay untouched (forwarded to the host).
    }
}
