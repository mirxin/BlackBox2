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
package xin.micro.blackbox.client.hook.proxies.vibrator;

import android.os.Process;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** IVibratorService (pre-Android 12): rewrites uid and calling package to the host identity. */
public final class VibratorStub {
    private static final String TAG = "VibratorStub";
    private static final String DESCRIPTOR = "android.os.IVibratorService";
    private static final String SERVICE = "vibrator";

    private VibratorStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; vibrator hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // signatures are (uid, ..., packageName, ...)
            hooks.put("vibrateMagnitude", new VibrateHook("vibrateMagnitude"));
            hooks.put("vibratePatternMagnitude", new VibrateHook("vibratePatternMagnitude"));
            hooks.put("vibrate", new VibrateHook("vibrate"));
            hooks.put("vibratePattern", new VibrateHook("vibratePattern"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register vibrator hooks", t);
        }
    }

    static final class VibrateHook extends BinderMethodHook {
        private final String method;

        VibrateHook(String method) {
            this.method = method;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof Integer) {
                args[0] = Process.myUid();
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callUnchecked(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
