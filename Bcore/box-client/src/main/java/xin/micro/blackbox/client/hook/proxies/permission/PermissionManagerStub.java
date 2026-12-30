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
package xin.micro.blackbox.client.hook.proxies.permission;

import android.content.pm.PackageManager;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceCallingPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.AllFilesAccess;

/** IPermissionManager (legacy) and ILegacyPermissionManager hook registrations. */
public final class PermissionManagerStub {
    private static final String TAG = "PermissionManagerStub";
    private static final String DESCRIPTOR = "android.permission.IPermissionManager";
    private static final String SERVICE = "permissionmgr";
    private static final String LEGACY_DESCRIPTOR =
            "android.permission.ILegacyPermissionManager";
    private static final String LEGACY_SERVICE = "legacy_permission";

    private PermissionManagerStub() {
    }

    public static void register() {
        // old ROMs (R~S) still have these three methods on IPermissionManager
        try {
            final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
            if (interfaceClass == null) {
                Log.w(TAG, DESCRIPTOR + " unavailable; legacy permission hooks stay un-installed");
            } else {
                final Map<String, BinderMethodHook> hooks = new HashMap<>();
                hooks.put("checkDeviceIdentifierAccess",
                        new ReplaceCallingPkgHook(SERVICE, "checkDeviceIdentifierAccess"));
                // all-files access is always granted; other permissions pass through untouched
                hooks.put("checkPermission", new AllFilesAccessHook());
                hooks.put("checkUidPermission", new AllFilesAccessHook());
                NativeBinderRegistry.register(
                        new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
            }
        } catch (Throwable t) {
            Log.e(TAG, "unable to register " + DESCRIPTOR + " hooks", t);
        }

        try {
            final Class<?> legacyClass = NativeCalls.interfaceOf(LEGACY_DESCRIPTOR);
            if (legacyClass == null) {
                Log.w(TAG, LEGACY_DESCRIPTOR
                        + " unavailable; device-identifier hook stays un-installed");
                return;
            }
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("checkDeviceIdentifierAccess",
                    new ReplaceCallingPkgHook(LEGACY_SERVICE, "checkDeviceIdentifierAccess"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(LEGACY_DESCRIPTOR, legacyClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register " + LEGACY_DESCRIPTOR + " hooks", t);
        }
    }

    /** Grants MANAGE_EXTERNAL_STORAGE checks; leaves every other permission to the real service. */
    static final class AllFilesAccessHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return null;
        }
    }
}
