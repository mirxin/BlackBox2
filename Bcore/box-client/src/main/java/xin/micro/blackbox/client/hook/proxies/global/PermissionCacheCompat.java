package xin.micro.blackbox.client.hook.proxies.global;

import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.hook.IInjectHook;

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

    @Override
    public boolean isBadEnv() {
        return false;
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
                sInstalled = true;
                Log.d(TAG, "framework permission cache disabled");
            } catch (Throwable t) {
                // Older ROMs simply do not have the method - nothing to do.
                Log.d(TAG, "disablePermissionCache unavailable: " + t);
            }
        }
    }
}
