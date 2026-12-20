package xin.micro.blackbox.client.hook.proxies.permission;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceCallingPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IUriGrantsManager: rewrites calling package; persistable URI grants are swallowed. */
public final class UriGrantsManagerStub {
    private static final String TAG = "UriGrantsManagerStub";
    private static final String DESCRIPTOR = "android.app.IUriGrantsManager";
    private static final String SERVICE = "uri_grants";

    private UriGrantsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; uri_grants hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getUriPermissions", new ReplaceCallingPkgHook(SERVICE, "getUriPermissions"));
            hooks.put("takePersistableUriPermission", new ConstantHook(null, true));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register uri_grants hooks", t);
        }
    }
}
