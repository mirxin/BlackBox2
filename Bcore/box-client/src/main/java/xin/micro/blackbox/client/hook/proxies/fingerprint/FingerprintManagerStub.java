package xin.micro.blackbox.client.hook.proxies.fingerprint;

import android.content.Context;

import mirror.android.hardware.fingerprint.IFingerprintService;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;

/**
 * Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.fingerprint.FingerprintManagerStub}.
 *
 * <p>Fingerprint service. Rewrites the calling package for detection/enrollment/authentication
 * calls.</p>
 * WARN: Context.FINGERPRINT_SERVICE has removed, I use "fingerprint" instead.
 */
public class FingerprintManagerStub extends BinderInvocationStub {

    private static final String FINGERPRINT_SERVICE = "fingerprint";
    public FingerprintManagerStub() {
        super(ServiceManager.getService.call(FINGERPRINT_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IFingerprintService.Stub.asInterface.call(
                ServiceManager.getService.call(FINGERPRINT_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(FINGERPRINT_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceLastPkgMethodHook("isHardwareDetected"));
        addMethodHook(new ReplaceLastPkgMethodHook("hasEnrolledFingerprints"));
        addMethodHook(new ReplaceLastPkgMethodHook("authenticate"));
        addMethodHook(new ReplaceLastPkgMethodHook("cancelAuthentication"));
        addMethodHook(new ReplaceLastPkgMethodHook("getEnrolledFingerprints"));
        addMethodHook(new ReplaceLastPkgMethodHook("getAuthenticatorId"));
    }
}
