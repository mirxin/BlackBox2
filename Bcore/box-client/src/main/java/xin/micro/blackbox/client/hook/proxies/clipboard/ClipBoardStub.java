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
package xin.micro.blackbox.client.hook.proxies.clipboard;

import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceLastPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/** IClipboard: rewrites the last argument (calling package) to the host package. */
public final class ClipBoardStub {
    private static final String TAG = "ClipBoardStub";
    private static final String DESCRIPTOR = "android.content.IClipboard";
    private static final String SERVICE = "clipboard";

    private ClipBoardStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; clipboard hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getPrimaryClip", new ReplaceLastPkgHook(SERVICE, "getPrimaryClip"));
            hooks.put("setPrimaryClip", new ReplaceLastPkgHook(SERVICE, "setPrimaryClip"));
            hooks.put("getPrimaryClipDescription",
                    new ReplaceLastPkgHook(SERVICE, "getPrimaryClipDescription"));
            hooks.put("hasPrimaryClip", new ReplaceLastPkgHook(SERVICE, "hasPrimaryClip"));
            hooks.put("addPrimaryClipChangedListener",
                    new ReplaceLastPkgHook(SERVICE, "addPrimaryClipChangedListener"));
            hooks.put("removePrimaryClipChangedListener",
                    new ReplaceLastPkgHook(SERVICE, "removePrimaryClipChangedListener"));
            hooks.put("hasClipboardText", new ReplaceLastPkgHook(SERVICE, "hasClipboardText"));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register clipboard hooks", t);
        }
    }
}
