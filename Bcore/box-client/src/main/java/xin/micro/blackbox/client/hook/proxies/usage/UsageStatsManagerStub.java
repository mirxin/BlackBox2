package xin.micro.blackbox.client.hook.proxies.usage;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceLastPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IUsageStatsManager: rewrites the last argument (calling package) to the host package. */
public final class UsageStatsManagerStub {
    private static final String TAG = "UsageStatsManagerStub";
    private static final String DESCRIPTOR = "android.app.usage.IUsageStatsManager";
    private static final String SERVICE = "usagestats";

    private UsageStatsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; usage stats hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("queryUsageStats",
                    new ReplaceLastPkgHook(SERVICE, "queryUsageStats"));
            hooks.put("queryConfigurationStats",
                    new ReplaceLastPkgHook(SERVICE, "queryConfigurationStats"));
            hooks.put("queryEvents", new ReplaceLastPkgHook(SERVICE, "queryEvents"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register usage stats hooks", t);
        }
    }
}
