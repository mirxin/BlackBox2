package xin.micro.blackbox.client.hook.proxies.appops;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceFirstPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

public final class FlymePermissionServiceStub {

    private static final String TAG = "FlymePermissionServiceStub";
    private static final String SERVICE = "flyme_permission";
    private static final String DESCRIPTOR = "meizu.security.IFlymePermissionService";

    private FlymePermissionServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("noteIntentOperation", new ReplaceFirstPkgHook(SERVICE, "noteIntentOperation"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register flyme_permission hooks", t);
        }
    }
}
