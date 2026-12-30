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
package xin.micro.blackbox.client.hook.proxies.appops;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceFirstPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

public final class FlymePermissionServiceStub {

    private static final String TAG = "FlymePermissionServiceStub";
    private static final String SERVICE = "flyme_permission";
    private static final String DESCRIPTOR = "meizu.security.IFlymePermissionService";

    private FlymePermissionServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("noteIntentOperation", new ReplaceFirstPkgHook(SERVICE, "noteIntentOperation"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register flyme_permission hooks", t);
        }
    }
}
