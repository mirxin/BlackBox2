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
package xin.micro.blackbox.client.hook.proxies.telephony;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

// ITelephonyRegistry hooks: replace the guest package name in args, then ask the real service.
public final class TelephonyRegistryStub {
    private static final String TAG = "TelephonyRegistryStub";
    private static final String DESCRIPTOR = "com.android.internal.telephony.ITelephonyRegistry";
    private static final String SERVICE = "telephony.registry";

    private TelephonyRegistryStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; telephony registry hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("listenWithEventList", new ReplacePkgHook("listenWithEventList"));
            hooks.put("addOnSubscriptionsChangedListener",
                    new ReplacePkgHook("addOnSubscriptionsChangedListener"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register telephony registry hooks", t);
        }
    }

    static void replacePackageInArgs(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof String) {
                String s = (String) args[i];
                if (isVirtualPackage(s)) {
                    args[i] = ClientCore.getInstance().getHostPackageName();
                }
            }
        }
    }

    static boolean isVirtualPackage(String s) {
        if (s == null) {
            return false;
        }
        return BClient.getVPackageName() != null && s.equals(BClient.getVPackageName());
    }

    // Methods are void; after rewriting args always claim so the original args are not forwarded.
    static final class ReplacePkgHook extends BinderMethodHook {
        private final String methodName;
        private final ThreadLocal<Boolean> intercepted = new ThreadLocal<>();

        ReplacePkgHook(String methodName) {
            this.methodName = methodName;
        }

        private static boolean mentionsVirtualPackage(Object[] args) {
            for (Object arg : args) {
                if (arg instanceof String && isVirtualPackage((String) arg)) {
                    return true;
                }
            }
            return false;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            intercepted.remove();
            if (args == null || !mentionsVirtualPackage(args)) {
                return null;
            }
            replacePackageInArgs(args);
            final Object result = NativeCalls.callQuietly(SERVICE, methodName, args);
            if (result == null) {
                intercepted.set(Boolean.TRUE);
            }
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            final Boolean hit = intercepted.get();
            intercepted.remove();
            return Boolean.TRUE.equals(hit);
        }
    }
}
