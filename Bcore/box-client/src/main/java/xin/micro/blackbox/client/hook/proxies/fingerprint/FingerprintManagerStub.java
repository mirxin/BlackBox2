package xin.micro.blackbox.client.hook.proxies.fingerprint;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.ReplaceLastPkgHook;

/**
 * Fingerprint service ({@code fingerprint})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.fingerprint.FingerprintManagerStub}. Rewrites the last
 * calling-package argument for detection/enrollment/authentication calls.</p>
 */
public final class FingerprintManagerStub {
    private static final String TAG = "FingerprintManagerStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}。
     */
    private static final String DESCRIPTOR = "android.hardware.fingerprint.IFingerprintService";
    /**
     * ServiceManager 里的名字（{@code Context.FINGERPRINT_SERVICE}）。
     */
    private static final String SERVICE = "fingerprint";

    private FingerprintManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; fingerprint hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("isHardwareDetected", new ReplaceLastPkgHook(SERVICE, "isHardwareDetected"));
            hooks.put("hasEnrolledFingerprints",
                    new ReplaceLastPkgHook(SERVICE, "hasEnrolledFingerprints"));
            hooks.put("authenticate", new ReplaceLastPkgHook(SERVICE, "authenticate"));
            hooks.put("cancelAuthentication", new ReplaceLastPkgHook(SERVICE, "cancelAuthentication"));
            hooks.put("getEnrolledFingerprints", new ReplaceLastPkgHook(SERVICE, "getEnrolledFingerprints"));
            hooks.put("getAuthenticatorId", new ReplaceLastPkgHook(SERVICE, "getAuthenticatorId"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register fingerprint hooks", t);
        }
    }

}
