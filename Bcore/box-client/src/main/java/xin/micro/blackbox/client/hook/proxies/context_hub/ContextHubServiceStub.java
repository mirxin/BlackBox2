package xin.micro.blackbox.client.hook.proxies.context_hub;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IContextHubService: fixed empty results. */
public final class ContextHubServiceStub {
    private static final String TAG = "ContextHubServiceStub";
    private static final String DESCRIPTOR = "android.hardware.location.IContextHubService";

    private ContextHubServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; contexthub hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("registerCallback", new ConstantHook(0));
            hooks.put("getContextHubInfo", new ConstantHook(null, true));
            hooks.put("getContextHubHandles", new ConstantHook(new int[]{}));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register contexthub hooks", t);
        }
    }
}
