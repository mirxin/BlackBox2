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
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.hook.proxies.ReplaceLastPkgHook;
import xin.micro.blackbox.client.managers.BPackageManager;

/**
 * Storage-stats service ({@code storagestats})，走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code
 * com.fun.vbox.client.hook.proxies.storage_stats.StorageStatsStub}. Rewrites storage-stat queries
 * to the host package and returns an empty {@link StorageStats} for vapps instead of leaking the
 * real on-disk footprint.</p>
 */
public final class StorageStatsStub {
    private static final String TAG = "StorageStatsStub";
    /**
     * AIDL 的 {@code DESCRIPTOR}。
     */
    private static final String DESCRIPTOR = "android.app.usage.IStorageStatsManager";
    /**
     * ServiceManager 里的名字（{@code Context.STORAGE_STATS_SERVICE}）。
     */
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
            Log.e(TAG, "unable to register storage stats hooks", t);
        }
    }

    /**
     * {@code queryStatsForPackage(volumeUuid, packageName, userId, callingPackage)}：虚拟包在真实
     * 服务里没有统计，直接给一个「形状正确、数值全 0」的 {@link StorageStats}；包不存在时按
     * AIDL 约定抛 {@code ParcelableException(NameNotFoundException)}。
     *
     * <p>参数布局按 rec 的 {@code IStorageStatsManager.aidl} 逐位对齐：下标 0 是 volumeUuid、
     * 1 是 packageName、2 是 userId、3 是 callingPackage（旧实现用「第一个 String + 最后一个
     * Integer」定位，在带 volumeUuid 的新布局上会拿错包名，这里按真实声明修正）。</p>
     */
    static final class QueryStatsForPackageHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 4
                    || !(args[1] instanceof String) || !(args[2] instanceof Integer)) {
                // 布局对不上：不认领，原样转发。
                return null;
            }
            final String packageName = (String) args[1];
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
