package xin.micro.blackbox.client.hook.proxies.global;

import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.client.utils.AllFilesAccess;

/**
 * Ported from the upstream snapshot's {@code service/NetworkPermissionCompat}.
 *
 * <p>Android caches permission check results in {@code PermissionManager} for the whole process.
 * Because a BlackBox guest shares the host process's cache, a decision taken for the host package
 * can be served for a virtual package. The framework exposes
 * {@code android.permission.PermissionManager#disablePermissionCache()} (Android 11+) exactly for
 * processes that impersonate other apps; it is called once, in the virtual process only.</p>
 */
public class PermissionCacheCompat implements IInjectHook {

    private static final String TAG = "PermissionCacheCompat";

    private static volatile boolean sInstalled;

    @Override
    public void injectHook() {
        install();
    }

    public static void install() {
        if (sInstalled) {
            return;
        }
        synchronized (PermissionCacheCompat.class) {
            if (sInstalled) {
                return;
            }
            try {
                Class<?> permissionManager = Class.forName("android.permission.PermissionManager");
                Method disablePermissionCache =
                        permissionManager.getDeclaredMethod("disablePermissionCache");
                disablePermissionCache.setAccessible(true);
                disablePermissionCache.invoke(null);
                Log.d(TAG, "framework permission cache disabled");
            } catch (Throwable t) {
                // Older ROMs simply do not have the method - nothing to do.
                Log.d(TAG, "disablePermissionCache unavailable: " + t);
            }
            // 上面只关掉 sPermissionCache；checkPackageNamePermission 与 app-op mode 各有一份
            // 独立缓存，访客的「未授予」结论同样会被记住，一并关掉（失败静默）。
            // 尤其是「所有文件访问」：hook 生效前 AppOpsManager 可能已经缓存了 MODE_DEFAULT。
            AllFilesAccess.disableFrameworkCaches();
            sInstalled = true;
        }
    }
}
