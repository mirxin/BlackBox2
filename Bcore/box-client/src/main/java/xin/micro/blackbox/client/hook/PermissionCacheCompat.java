package xin.micro.blackbox.client.hook;

import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.utils.AllFilesAccess;

/** 关闭框架进程级权限缓存（宿主结论会命中访客）；只在虚拟进程注入。 */
public class PermissionCacheCompat implements IInjectHook {
    private static final String TAG = "PermissionCacheCompat";

    private static volatile boolean installed;

    public static void install() {
        if (installed) {
            return;
        }
        synchronized (PermissionCacheCompat.class) {
            if (installed) {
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
                // 旧 ROM 没有 disablePermissionCache，忽略。
                Log.d(TAG, "disablePermissionCache unavailable: " + t);
            }
            // 同时清理 PackageManager 与 AppOps 缓存（尤其 AllFilesAccess）。
            AllFilesAccess.disableFrameworkCaches();
            installed = true;
        }
    }

    @Override
    public void injectHook() {
        install();
    }
}
