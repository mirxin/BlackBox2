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
package xin.micro.blackbox.client.hook.proxies.session;

import android.content.Context;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

// ISessionManager hooks: only createSession rewrites its packageName argument.
// ISession/ISessionController stay unhooked: those binders cannot be reached via NativeCalls.
public final class MediaSessionManagerStub {
    private static final String TAG = "MediaSessionManagerStub";
    private static final String DESCRIPTOR = "android.media.session.ISessionManager";
    private static final String SERVICE = Context.MEDIA_SESSION_SERVICE;

    private MediaSessionManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; media session hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("createSession", new CreateSessionHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // Registration must not break HookManager.init().
            Log.e(TAG, "unable to register media session hooks", t);
        }
    }

    // createSession(packageName, sessionCb, tag, sessionInfo, userId): only index 0 is the pkg.
    static final class CreateSessionHook extends BinderMethodHook {
        private static final String METHOD = "createSession";

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 0 && args[0] instanceof String) {
                args[0] = ClientCore.getInstance().getHostPackageName();
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
