package xin.micro.blackbox.client.hook.proxies.media.router;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.ReplaceCallingPkgHook;

// IMediaRouterService hooks: rewrite the first installed package argument.
public final class MediaRouterServiceStub {
    private static final String TAG = "MediaRouterServiceStub";
    private static final String DESCRIPTOR = "android.media.IMediaRouterService";
    private static final String SERVICE = "media_router";

    private MediaRouterServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; media router hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("registerClientAsUser", new ReplaceCallingPkgHook(SERVICE, "registerClientAsUser"));
            hooks.put("registerRouter2", new ReplaceCallingPkgHook(SERVICE, "registerRouter2"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register media router hooks", t);
        }
    }

}
