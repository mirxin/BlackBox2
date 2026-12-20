package xin.micro.blackbox.client.hook.proxies.battery_stats;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.server.user.BUserHandle;

/** IBatteryStats.takeUidSnapshot: maps guest uid to host uid, replies null on failure. */
public final class BatteryStatsHub {
    private static final String TAG = "BatteryStatsHub";
    private static final String DESCRIPTOR = "com.android.internal.app.IBatteryStats";
    private static final String SERVICE = "batterystats";

    private BatteryStatsHub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; battery stats hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("takeUidSnapshot", new TakeUidSnapshotHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register battery stats hooks", t);
        }
    }

    /** takeUidSnapshot(int uid): rewrite the virtual uid, swallow SecurityException as null. */
    static final class TakeUidSnapshotHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                for (int i = args.length - 1; i >= 0; i--) {
                    if (args[i] instanceof Integer) {
                        int uid = (int) args[i];
                        if (uid == BClient.getVuid()
                                || uid == BUserHandle.getAppId(Process.myUid())) {
                            args[i] = Process.myUid();
                        }
                        break;
                    }
                }
            }
            return NativeCalls.callQuietly(SERVICE, "takeUidSnapshot", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
