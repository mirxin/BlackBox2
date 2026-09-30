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
 */
public class FingerprintManagerStub extends BinderInvocationStub {

    public FingerprintManagerStub() {
        super(ServiceManager.getService.call(Context.FINGERPRINT_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IFingerprintService.Stub.asInterface.call(
                ServiceManager.getService.call(Context.FINGERPRINT_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.FINGERPRINT_SERVICE);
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
