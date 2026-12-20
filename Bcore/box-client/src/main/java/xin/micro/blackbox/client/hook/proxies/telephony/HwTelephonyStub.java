package xin.micro.blackbox.client.hook.proxies.telephony;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.ConstantHook;

// Huawei vendor telephony: getUniqueDeviceId returns "" like other device-id hooks.
// IHwTelephony is vendor-only (no AOSP AIDL); descriptor matches the old mirror class name.
public final class HwTelephonyStub {
    private static final String TAG = "HwTelephonyStub";
    private static final String DESCRIPTOR = "com.android.internal.telephony.IHwTelephony";

    private HwTelephonyStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable (vendor interface); huawei telephony hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getUniqueDeviceId", new ConstantHook(""));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register huawei telephony hooks", t);
        }
    }

}
