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
package xin.micro.blackbox.client.hook.proxies.power;

import android.os.WorkSource;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** IPowerManager: rewrites calling package/WorkSource; SecurityException is swallowed. */
public final class PowerManagerStub {
    private static final String TAG = "PowerManagerStub";
    private static final String DESCRIPTOR = "android.os.IPowerManager";
    private static final String SERVICE = "power";

    private PowerManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; power hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("wakeUp", new ReplacePkgAndAskHook("wakeUp", false));

            // acquireWakeLock: replace the 3rd String (sequence=2) and clear WorkSource
            ReplacePkgAndAskHook acquire = new ReplacePkgAndAskHook("acquireWakeLock", true);
            acquire.sequence = 2;
            hooks.put("acquireWakeLock", acquire);

            hooks.put("acquireWakeLockWithUid",
                    new ReplacePkgAndAskHook("acquireWakeLockWithUid", true));

            // old behavior: clear WorkSource and return false without calling the real service
            hooks.put("updateWakeLockWorkSource", new UpdateWakeLockWorkSourceHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register power hooks", t);
        }
    }

    private static void replaceWorkSource(Object[] args) {
        if (args == null) {
            return;
        }
        for (int i = 0; i < args.length; i++) {
            if (args[i] instanceof WorkSource) {
                args[i] = null;
                break;
            }
        }
    }

    /** Replaces callingPackage (last String, or nth when sequence > 0), clears WorkSource, asks real. */
    static final class ReplacePkgAndAskHook extends BinderMethodHook {
        private final String method;
        private final boolean clearWorkSource;
        /** 0 = last String; > 0 = 1-based String occurrence (replaceSequenceAppPkg). */
        int sequence;

        ReplacePkgAndAskHook(String method, boolean clearWorkSource) {
            this.method = method;
            this.clearWorkSource = clearWorkSource;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (sequence > 0) {
                MethodParameterUtils.replaceSequenceAppPkg(args, sequence);
            } else {
                MethodParameterUtils.replaceLastAppPkg(args);
            }
            if (clearWorkSource) {
                replaceWorkSource(args);
            }
            try {
                return NativeCalls.callUnchecked(SERVICE, method, args);
            } catch (SecurityException e) {
                // old behavior: SecurityException means "success" (null/0)
                return null;
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** Clears WorkSource and truncates (void method). */
    static final class UpdateWakeLockWorkSourceHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            replaceWorkSource(args);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
