package xin.micro.blackbox.client.hook.proxies.storage_stats;

import android.app.usage.StorageStats;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.ParcelableException;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceLastPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/** IStorageStatsManager: rewrites queries to host; per-package stats reply an empty StorageStats. */
public final class StorageStatsStub {
    private static final String TAG = "StorageStatsStub";
    private static final String DESCRIPTOR = "android.app.usage.IStorageStatsManager";
    private static final String SERVICE = "storagestats";

    private StorageStatsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; storage stats hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getTotalBytes", new ReplaceLastPkgHook(SERVICE, "getTotalBytes"));
            hooks.put("getCacheBytes", new ReplaceLastPkgHook(SERVICE, "getCacheBytes"));
            hooks.put("getCacheQuotaBytes", new ReplaceLastPkgHook(SERVICE, "getCacheQuotaBytes"));
            hooks.put("queryStatsForUser", new ReplaceLastPkgHook(SERVICE, "queryStatsForUser"));
            hooks.put("queryExternalStatsForUser",
                    new ReplaceLastPkgHook(SERVICE, "queryExternalStatsForUser"));
            hooks.put("queryStatsForUid", new ReplaceLastPkgHook(SERVICE, "queryStatsForUid"));
            hooks.put("queryStatsForPackage", new QueryStatsForPackageHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register storage stats hooks", t);
        }
    }

    /** queryStatsForPackage(volumeUuid, packageName, userId, callingPackage). */
    static final class QueryStatsForPackageHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 4
                    || !(args[1] instanceof String packageName) || !(args[2] instanceof Integer)) {
                return null;
            }
            final int userId = (int) args[2];
            final ApplicationInfo appInfo = BPackageManager.get()
                    .getApplicationInfo(packageName, 0, userId);
            if (appInfo == null) {
                throw new ParcelableException(new PackageManager.NameNotFoundException(packageName));
            }
            final StorageStats stats = mirror.android.app.usage.StorageStats.ctor.newInstance();
            mirror.android.app.usage.StorageStats.cacheBytes.set(stats, 0);
            mirror.android.app.usage.StorageStats.codeBytes.set(stats, 0);
            mirror.android.app.usage.StorageStats.dataBytes.set(stats, 0);
            return stats;
        }
    }
}
