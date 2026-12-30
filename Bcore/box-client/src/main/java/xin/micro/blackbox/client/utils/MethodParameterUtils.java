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

import android.os.Process;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.ArrayUtils;

public class MethodParameterUtils {

    public static <T> T getFirstParam(Object[] args, Class<T> tClass) {
        if (args == null) {
            return null;
        }
        int index = ArrayUtils.indexOfFirst(args, tClass);
        if (index != -1) {
            return (T) args[index];
        }
        return null;
    }

    public static String replaceFirstAppPkg(Object[] args) {
        if (args == null) {
            return null;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof String value) {
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    args[i] = ClientCore.getInstance().getHostPackageName();
                    return value;
                }
            }
        }
        return null;
    }

    public static void replaceAllAppPkg(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] == null)
                continue;
            if (args[i] instanceof String value) {
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    args[i] = ClientCore.getInstance().getHostPackageName();
                }
            }
        }
    }

    public static void replaceLastUserId(Object[] args) {
        int index = ArrayUtils.indexOfLast(args, Integer.class);
        if (index != -1) {
            int uid = (int) args[index];
            if (uid == BClient.getVuid()) {
                args[index] = Process.myUid();
            }
        }
    }

    // The last broadcast arg is the target userId; collapse it to the host user to avoid
    // INTERACT_ACROSS_USERS denial.
    public static void replaceBroadcastUserId(Object[] args) {
        if (args == null || args.length == 0) {
            return;
        }
        int index = args.length - 1;
        if (!(args[index] instanceof Integer)) {
            return;
        }
        int hostUserId = BUserHandle.getUserId(Process.myUid());
        if ((int) args[index] != hostUserId) {
            args[index] = hostUserId;
        }
    }

    public static String replaceLastAppPkg(Object[] args) {
        int index = ArrayUtils.indexOfLast(args, String.class);
        if (index != -1) {
            String pkg = (String) args[index];
            args[index] = ClientCore.getInstance().getHostPackageName();
            return pkg;
        }
        return null;
    }

    public static String replaceSequenceAppPkg(Object[] args, int sequence) {
        int index = ArrayUtils.indexOf(args, String.class, sequence);
        if (index != -1) {
            String pkg = (String) args[index];
            args[index] = ClientCore.getInstance().getHostPackageName();
            return pkg;
        }
        return null;
    }

    public static int getIndex(Object[] args, Class<?> type) {
        return getIndex(args, type, 0);
    }

    public static int getIndex(Object[] args, Class<?> type, int start) {
        for (int i = start; i < args.length; i++) {
            Object obj = args[i];
            if (obj != null && obj.getClass() == type) {
                return i;
            }
            if (type.isInstance(obj)) {
                return i;
            }
        }
        return -1;
    }

    // Replace args exactly equal to the guest package (uid is the host's); returns old package.
    public static String replaceGuestCallingPackage(Object[] args) {
        return replaceGuestCallingPackage(null, args);
    }

    // When method is non-null, only rewrite parameters declared as String.
    public static String replaceGuestCallingPackage(Method method, Object[] args) {
        if (args == null || args.length == 0) {
            return null;
        }
        String guestPackageName = BClient.getVPackageName();
        if (guestPackageName == null) {
            return null;
        }
        String hostPackageName = ClientCore.getInstance().getHostPackageName();
        if (hostPackageName == null || guestPackageName.equals(hostPackageName)) {
            return null;
        }
        Class<?>[] parameterTypes = method == null ? null : method.getParameterTypes();
        String replaced = null;
        for (int i = 0; i < args.length; i++) {
            if (parameterTypes != null && (i >= parameterTypes.length
                    || parameterTypes[i] != String.class)) {
                continue;
            }
            if (guestPackageName.equals(args[i])) {
                args[i] = hostPackageName;
                replaced = guestPackageName;
            }
        }
        return replaced;
    }

}
