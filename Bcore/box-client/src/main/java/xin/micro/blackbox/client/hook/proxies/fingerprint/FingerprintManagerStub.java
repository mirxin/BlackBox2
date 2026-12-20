package xin.micro.blackbox.client.hook.proxies.fingerprint;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceLastPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IFingerprintService: rewrites the last calling-package argument. */
public final class FingerprintManagerStub {
    private static final String TAG = "FingerprintManagerStub";
    private static final String DESCRIPTOR = "android.hardware.fingerprint.IFingerprintService";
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
            hooks.put("getEnrolledFingerprints",
                    new ReplaceLastPkgHook(SERVICE, "getEnrolledFingerprints"));
            hooks.put("getAuthenticatorId", new ReplaceLastPkgHook(SERVICE, "getAuthenticatorId"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register fingerprint hooks", t);
        }
    }
}
