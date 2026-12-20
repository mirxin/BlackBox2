package xin.micro.blackbox.client.hook.proxies.view;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceCallingPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

// IGraphicsStats hooks: requestBufferForProcess with callingPackage rewritten.
public final class GraphicsStatsStub {
    private static final String TAG = "GraphicsStatsStub";
    private static final String DESCRIPTOR = "android.view.IGraphicsStats";
    private static final String SERVICE = "graphicsstats";

    private GraphicsStatsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; graphicsstats hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("requestBufferForProcess",
                    new ReplaceCallingPkgHook(SERVICE, "requestBufferForProcess"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register graphicsstats hooks", t);
        }
    }
}
