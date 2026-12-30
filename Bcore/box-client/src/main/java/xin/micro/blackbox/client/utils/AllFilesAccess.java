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
package xin.micro.blackbox.client.utils;

import android.app.AppOpsManager;
import android.util.Log;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;

import xin.micro.blackbox.utils.compat.BuildCompat;

/** Helpers for faking MANAGE_EXTERNAL_STORAGE to guests sharing the host uid. */
public final class AllFilesAccess {

    // AppOpsManager.OP_MANAGE_EXTERNAL_STORAGE, only valid on R+.
    public static final int OP_MANAGE_EXTERNAL_STORAGE = 92;
    public static final String PERMISSION = "android.permission.MANAGE_EXTERNAL_STORAGE";
    private static final String TAG = "AllFilesAccess";
    private static Constructor<?> syncNotedAppOpCtor;
    private static boolean syncNotedAppOpCtorResolved;

    private AllFilesAccess() {
    }

    public static boolean isSupported() {
        return BuildCompat.isR();
    }

    public static boolean isManageExternalStorageOp(Object[] args, int index) {
        if (!isSupported() || args == null || index < 0 || index >= args.length) {
            return false;
        }
        Object value = args[index];
        return value instanceof Integer && (Integer) value == OP_MANAGE_EXTERNAL_STORAGE;
    }

    // Vendor ROMs disagree on the permission argument index, so scan all args.
    public static boolean hasManageExternalStoragePermission(Object[] args) {
        if (args == null) {
            return false;
        }
        for (Object arg : args) {
            if (PERMISSION.equals(arg)) {
                return true;
            }
        }
        return false;
    }

    public static Object newSyncNotedAppOp(int opMode, int opCode, String attributionTag,
                                           String packageName) {
        if (!isSupported()) {
            return null;
        }
        try {
            Class<?> cls = Class.forName("android.app.SyncNotedAppOp");
            Constructor<?> ctor = resolveSyncNotedAppOpCtor(cls);
            if (ctor != null) {
                return ctor.newInstance(opMode, opCode, attributionTag, packageName);
            }
            // Public ctor defaults to MODE_IGNORED; return null if the mode cannot be fixed.
            Constructor<?> publicCtor = cls.getDeclaredConstructor(int.class, String.class);
            publicCtor.setAccessible(true);
            Object op = publicCtor.newInstance(opCode, attributionTag);
            if (!setField(cls, op, "mOpMode", opMode)) {
                return null;
            }
            if (packageName != null) {
                setField(cls, op, "mPackageName", packageName);
            }
            return op;
        } catch (Throwable t) {
            Log.w(TAG, "newSyncNotedAppOp failed: " + t);
            return null;
        }
    }

    public static Object newAllowedSyncNotedAppOp(int opCode, String attributionTag,
                                                  String packageName) {
        return newSyncNotedAppOp(AppOpsManager.MODE_ALLOWED, opCode, attributionTag, packageName);
    }

    private static Constructor<?> resolveSyncNotedAppOpCtor(Class<?> cls) {
        if (!syncNotedAppOpCtorResolved) {
            syncNotedAppOpCtorResolved = true;
            try {
                syncNotedAppOpCtor = cls.getDeclaredConstructor(
                        int.class, int.class, String.class, String.class);
                syncNotedAppOpCtor.setAccessible(true);
            } catch (Throwable t) {
                Log.d(TAG, "SyncNotedAppOp(int,int,String,String) unavailable: " + t);
            }
        }
        return syncNotedAppOpCtor;
    }

    private static boolean setField(Class<?> cls, Object target, String name, Object value) {
        try {
            Field field = cls.getDeclaredField(name);
            field.setAccessible(true);
            field.set(target, value);
            return true;
        } catch (Throwable t) {
            Log.d(TAG, "cannot set SyncNotedAppOp." + name + ": " + t);
            return false;
        }
    }

    // Guest and host share one process, so shared permission/appop caches must be disabled.
    public static void disableFrameworkCaches() {
        if (!isSupported()) {
            return;
        }
        invokeStatic("android.permission.PermissionManager", "disablePermissionCache");
        invokeStatic("android.permission.PermissionManager", "disablePackageNamePermissionCache");
        invokeStatic("android.app.AppOpsManager", "disableAppOpModeCache");
    }

    private static void invokeStatic(String className, String methodName) {
        try {
            Class<?> cls = Class.forName(className);
            Method method = cls.getDeclaredMethod(methodName);
            method.setAccessible(true);
            method.invoke(null);
            Log.d(TAG, className + "#" + methodName + " ok");
        } catch (Throwable t) {
            Log.d(TAG, className + "#" + methodName + " unavailable: " + t);
        }
    }
}
