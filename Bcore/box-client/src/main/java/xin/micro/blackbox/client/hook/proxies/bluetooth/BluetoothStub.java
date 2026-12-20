package xin.micro.blackbox.client.hook.proxies.bluetooth;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IBluetooth.getAddress: never leaks the host hardware MAC. */
public final class BluetoothStub {
    private static final String TAG = "BluetoothStub";
    private static final String DESCRIPTOR = "android.bluetooth.IBluetooth";
    private static final String FAKE_ADDRESS = "02:00:00:00:00:00";

    private BluetoothStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; bluetooth hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getAddress", new GetAddressHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register bluetooth hooks", t);
        }
    }

    private static String fakeAddress() {
        return DeviceConfig.get().bluetoothMacOr(FAKE_ADDRESS);
    }

    /** getAddress(): truncates with the configured fake or an unroutable local address. */
    static final class GetAddressHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            final String address = fakeAddress();
            return address != null ? address : FAKE_ADDRESS;
        }
    }
}
