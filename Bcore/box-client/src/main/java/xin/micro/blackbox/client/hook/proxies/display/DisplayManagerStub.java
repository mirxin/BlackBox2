package xin.micro.blackbox.client.hook.proxies.display;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceFirstPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IDisplayManager: createVirtualDisplay rewrites calling package then asks the real service. */
public final class DisplayManagerStub {
    private static final String TAG = "DisplayManagerStub";
    private static final String DESCRIPTOR = "android.hardware.display.IDisplayManager";
    private static final String SERVICE = "display";

    private DisplayManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; display hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("createVirtualDisplay",
                    new ReplaceFirstPkgHook(SERVICE, "createVirtualDisplay"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register display hooks", t);
        }
    }
}
