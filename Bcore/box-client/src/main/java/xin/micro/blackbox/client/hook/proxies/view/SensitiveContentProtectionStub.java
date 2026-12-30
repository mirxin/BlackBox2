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
package xin.micro.blackbox.client.hook.proxies.view;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

// Android 14+ sensitive-content protection: rewrite any installed guest package in args.
// Descriptor is vendor-side; resolve it from the live binder, falling back to the stub name.
public final class SensitiveContentProtectionStub {
    private static final String TAG = "SensitiveContentProtectionStub";
    private static final String FALLBACK_DESCRIPTOR =
            "android.view.ISensitiveContentProtectionManager";
    private static final String SERVICE = "sensitive_content_protection_service";

    private SensitiveContentProtectionStub() {
    }

    public static void register() {
        final String descriptor = HookUtils.resolveDescriptor(TAG, SERVICE, FALLBACK_DESCRIPTOR);
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            Log.w(TAG, descriptor + " unavailable; sensitive content hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("setSensitiveContentProtection", new SetHook());
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register sensitive content hooks", t);
        }
    }

    static final class SetHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceAllAppPkg(args);
            return NativeCalls.callUnchecked(SERVICE, "setSensitiveContentProtection", args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
