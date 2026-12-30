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
package xin.micro.blackbox.client.hook.proxies.persistent_data_block;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.ConstantHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IPersistentDataBlockService: hides FRP / OEM unlock state. */
public final class PersistentDataBlockServiceStub {
    private static final String TAG = "PersistentDataBlockServiceStub";
    private static final String DESCRIPTOR =
            "android.service.persistentdata.IPersistentDataBlockService";

    private PersistentDataBlockServiceStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; persistent data block hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("write", new ConstantHook(-1));
            hooks.put("read", new ConstantHook(new byte[0]));
            hooks.put("wipe", new ConstantHook(null, true));
            hooks.put("getDataBlockSize", new ConstantHook(0));
            hooks.put("getMaximumDataBlockSize", new ConstantHook(0L));
            hooks.put("setOemUnlockEnabled", new ConstantHook(null, true));
            hooks.put("getOemUnlockEnabled", new ConstantHook(Boolean.FALSE));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register persistent data block hooks", t);
        }
    }
}
