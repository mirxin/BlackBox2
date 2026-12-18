package xin.micro.blackbox.client.hook.proxies.context;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.ReplaceCallingPkgHook;

/**
 * Restrictions service ({@code restrictions})，走 native binder 拦截。
 *
 * <p>Rewrites the calling package (first installed package argument) for restriction queries and
 * permission-response notifications, then asks the real service.</p>
 */
public final class RestrictionsManagerStub {
    private static final String TAG = "RestrictionsManagerStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}。
     */
    private static final String DESCRIPTOR = "android.content.IRestrictionsManager";
    /**
     * ServiceManager 里的名字（{@code Context.RESTRICTIONS_SERVICE}）。
     */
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
