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

import android.content.ComponentName;
import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Method;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

/** Hook 登记 / 参数解析共用小工具。 */
public final class HookUtils {
    private HookUtils() {
    }

    // 不能用 type.getMethod(name)：那是零参重载（会 NoSuchMethodException，踩过）。
    public static Method findMethod(Class<?> type, String name) {
        for (Method method : type.getMethods()) {
            if (method.getName().equals(name)) {
                return method;
            }
        }
        return null;
    }

    public static boolean isVirtualPackage(String packageName) {
        return packageName != null
                && BPackageManager.get().isInstalled(packageName, BClient.getUserId());
    }

    public static ComponentName firstComponent(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof ComponentName) {
                return (ComponentName) arg;
            }
        }
        return null;
    }

    public static String lastString(Object[] args) {
        if (args == null) {
            return null;
        }
        for (int i = args.length - 1; i >= 0; i--) {
            if (args[i] instanceof String) {
                return (String) args[i];
            }
        }
        return null;
    }

    // 用真实 binder 的 getInterfaceDescriptor 解析 vendor/@hide 描述符，失败回退 fallback。
    public static String resolveDescriptor(String tag, String service, String fallback) {
        try {
            final IBinder binder = NativeCalls.binderOf(service);
            if (binder != null) {
                final String descriptor = binder.getInterfaceDescriptor();
                if (descriptor != null && !descriptor.isEmpty()) {
                    return descriptor;
                }
            }
        } catch (Throwable t) {
            Log.w(tag, "cannot resolve " + service + " descriptor", t);
        }
        return fallback;
    }
}
