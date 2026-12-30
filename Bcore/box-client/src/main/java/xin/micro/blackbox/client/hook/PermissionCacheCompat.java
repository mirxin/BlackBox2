/*
 * Copyright (C) 2026 Micro(mail@micro.xin)
 *
 * This file is part of BlackBox2.
 *
 * BlackBox2 is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BlackBox2 is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with BlackBox2.  If not, see <https://www.gnu.org/licenses/>.
 */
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
