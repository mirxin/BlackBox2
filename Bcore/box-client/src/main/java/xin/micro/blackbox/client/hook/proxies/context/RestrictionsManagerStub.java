package xin.micro.blackbox.client.hook.proxies.context;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceCallingPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Restrictions service via native binder interception: rewrite calling package, then ask real service.
 */
public final class RestrictionsManagerStub {
    private static final String TAG = "RestrictionsManagerStub";
    private static final String DESCRIPTOR = "android.content.IRestrictionsManager";
    private static final String SERVICE = "restrictions";

    private RestrictionsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; restrictions hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getApplicationRestrictions",
                    new ReplaceCallingPkgHook(SERVICE, "getApplicationRestrictions"));
            hooks.put("notifyPermissionResponse",
                    new ReplaceCallingPkgHook(SERVICE, "notifyPermissionResponse"));
            hooks.put("requestPermission", new ReplaceCallingPkgHook(SERVICE, "requestPermission"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register restrictions hooks", t);
        }
    }

}
