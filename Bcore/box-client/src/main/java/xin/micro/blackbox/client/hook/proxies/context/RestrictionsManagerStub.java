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
package xin.micro.blackbox.client.hook.proxies.context;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceCallingPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * Restrictions service via native binder interception: rewrite calling package, then ask real service.
 */
public final class RestrictionsManagerStub {
    private static final String TAG = "RestrictionsManagerStub";
    private static final String DESCRIPTOR = "android.content.IRestrictionsManager";
    private static final String SERVICE = "restrictions";

    private RestrictionsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; restrictions hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getApplicationRestrictions",
                    new ReplaceCallingPkgHook(SERVICE, "getApplicationRestrictions"));
            hooks.put("notifyPermissionResponse",
                    new ReplaceCallingPkgHook(SERVICE, "notifyPermissionResponse"));
            hooks.put("requestPermission", new ReplaceCallingPkgHook(SERVICE, "requestPermission"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register restrictions hooks", t);
        }
    }

}
