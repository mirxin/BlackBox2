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

import android.os.Build;
import android.util.Log;

import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.Collections;
import java.util.HashSet;
import java.util.Set;

/** Applies the guest's targetSdkVersion to Android's behavior-change delegate. */
public final class AppCompatCompat {

    private static final String TAG = "AppCompatCompat";

    // PendingIntent.PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED
    private static final long PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED = 160794467L;

    private static final Set<Long> disabledChanges = Collections.synchronizedSet(new HashSet<>());
    private static boolean installed;

    private AppCompatCompat() {
    }

    public static void applyForGuest(int targetSdkVersion) {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
            return;
        }
        // Only pre-S targetSdk needs the old PendingIntent mutability behavior.
        if (targetSdkVersion < Build.VERSION_CODES.S) {
            disabledChanges.add(PENDING_INTENT_EXPLICIT_MUTABILITY_REQUIRED);
        }
        if (disabledChanges.isEmpty()) {
            return;
        }
        install();
    }

    private static synchronized void install() {
        if (installed) {
            return;
        }
        try {
            Class<?> compatibility = Class.forName("android.compat.Compatibility");
            Class<?> delegateType =
                    Class.forName("android.compat.Compatibility$BehaviorChangeDelegate");
            Method getter = compatibility.getDeclaredMethod("getBehaviorChangeDelegate");
            final Object delegate = getter.invoke(null);
            Object wrapper = Proxy.newProxyInstance(delegateType.getClassLoader(),
                    new Class<?>[]{delegateType}, (proxy, method, args) -> {
                        if ("isChangeEnabled".equals(method.getName())
                                && args != null && args.length == 1
                                && args[0] instanceof Long
                                && disabledChanges.contains(args[0])) {
                            return false;
                        }
                        try {
                            return method.invoke(delegate, args);
                        } catch (InvocationTargetException e) {
                            throw e.getCause();
                        }
                    });
            Method setter =
                    compatibility.getDeclaredMethod("setBehaviorChangeDelegate", delegateType);
            setter.invoke(null, wrapper);
            installed = true;
            Log.i(TAG, "installed behavior-change delegate, disabled=" + disabledChanges);
        } catch (Throwable t) {
            // Factory ROMs may lack the hidden API; keep framework defaults.
            Log.w(TAG, "cannot install behavior-change delegate", t);
        }
    }
}
