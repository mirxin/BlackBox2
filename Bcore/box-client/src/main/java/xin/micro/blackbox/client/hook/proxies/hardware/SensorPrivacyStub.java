package xin.micro.blackbox.client.hook.proxies.hardware;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** ISensorPrivacyManager: guests never inherit the host's global sensor toggles. */
public final class SensorPrivacyStub {
    private static final String TAG = "SensorPrivacyStub";
    private static final String DESCRIPTOR = "android.hardware.ISensorPrivacyManager";

    private SensorPrivacyStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; sensor privacy hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("isSensorPrivacyEnabled", new ConstantHook(Boolean.FALSE));
            hooks.put("isIndividualSensorPrivacyEnabled", new ConstantHook(Boolean.FALSE));
            // setSensorPrivacy* stay untouched (forwarded to the host service)
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register sensor privacy hooks", t);
        }
    }
}
