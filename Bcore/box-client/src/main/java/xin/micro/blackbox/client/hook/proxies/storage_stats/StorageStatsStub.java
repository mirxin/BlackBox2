package xin.micro.blackbox.client.hook.proxies.storage_stats;

import android.app.usage.StorageStats;
import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.ParcelableException;

import java.lang.reflect.Method;

import mirror.android.app.usage.IStorageStatsManager;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.storage_stats.StorageStatsStub}.
 *
 * <p>Rewrites storage-stat queries to the host package and returns an empty {@link StorageStats}
 * for vapps instead of leaking the real on-disk footprint.</p>
 */
public class StorageStatsStub extends BinderInvocationStub {

    public StorageStatsStub() {
        super(ServiceManager.getService.call(Context.STORAGE_STATS_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IStorageStatsManager.Stub.asInterface.call(
                ServiceManager.getService.call(Context.STORAGE_STATS_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.STORAGE_STATS_SERVICE);
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new ReplaceLastPkgMethodHook("getTotalBytes"));
        addMethodHook(new ReplaceLastPkgMethodHook("getCacheBytes"));
        addMethodHook(new ReplaceLastPkgMethodHook("getCacheQuotaBytes"));
        addMethodHook(new ReplaceLastPkgMethodHook("queryStatsForUser"));
        addMethodHook(new ReplaceLastPkgMethodHook("queryExternalStatsForUser"));
        addMethodHook(new ReplaceLastPkgMethodHook("queryStatsForUid"));
        addMethodHook(new StaticMethodHook("queryStatsForPackage") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                int packageNameIndex = MethodParameterUtils.getIndex(args, String.class);
                int userIdIndex = lastIntegerIndex(args);
                if (packageNameIndex != -1 && userIdIndex != -1) {
                    String packageName = (String) args[packageNameIndex];
                    int userId = (int) args[userIdIndex];
                    return queryStatsForPackage(packageName, userId);
                }
                return super.hook(who, method, args);
            }
        });
    }

    private static int lastIntegerIndex(Object[] args) {
        if (args == null) {
            return -1;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof Integer) {
                return i;
            }
        }
        return -1;
    }

    private StorageStats queryStatsForPackage(String packageName, int userId) {
        ApplicationInfo appInfo = BPackageManager.get().getApplicationInfo(packageName, 0, userId);
        if (appInfo == null) {
            throw new ParcelableException(new PackageManager.NameNotFoundException(packageName));
        }
        StorageStats stats = mirror.android.app.usage.StorageStats.ctor.newInstance();
        mirror.android.app.usage.StorageStats.cacheBytes.set(stats, 0);
        mirror.android.app.usage.StorageStats.codeBytes.set(stats, 0);
        mirror.android.app.usage.StorageStats.dataBytes.set(stats, 0);
        return stats;
    }
}
