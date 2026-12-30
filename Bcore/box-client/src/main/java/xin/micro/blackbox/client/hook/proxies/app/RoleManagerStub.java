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
package xin.micro.blackbox.client.hook.proxies.app;

import android.util.Log;

import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;

public final class RoleManagerStub {

    public static final String TAG = "RoleManagerStub";

    private static final String DESCRIPTOR = "android.app.role.IRoleManager";
    private static final String SERVICE = "role";
    // AIDL transaction names only; public RoleManager Java method names never match a binder code.
    private static final String[] ROLE_CALLS = {
            "isRoleAvailable",
            "isRoleHeld",
            "getRoleHoldersAsUser",
            "addRoleHolderAsUser",
            "removeRoleHolderAsUser",
            "clearRoleHoldersAsUser",
    };
    private static final String[] VOID_CALLS = {
            "addRoleHolderAsUser",
            "removeRoleHolderAsUser",
            "clearRoleHoldersAsUser",
    };

    private RoleManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.i(TAG, DESCRIPTOR + " is absent on this ROM, skip");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            for (String name : ROLE_CALLS) {
                hooks.put(name, new ReplaceGuestPackageHook(name, isVoid(name)));
            }
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register role hooks", t);
        }
    }

    private static boolean isVoid(String method) {
        for (String candidate : VOID_CALLS) {
            if (candidate.equals(method)) {
                return true;
            }
        }
        return false;
    }

    static final class ReplaceGuestPackageHook extends BinderMethodHook {

        private final String method;
        private final boolean voidMethod;

        ReplaceGuestPackageHook(String method, boolean voidMethod) {
            this.method = method;
            this.voidMethod = voidMethod;
        }

        private static void rewrite(Object[] args) {
            if (args == null) {
                return;
            }
            final String host = ClientCore.getInstance().getHostPackageName();
            if (host == null) {
                return;
            }
            for (int i = 0; i < args.length; i++) {
                if (!(args[i] instanceof String)) {
                    continue;
                }
                final String value = (String) args[i];
                if (value.equals(host)) {
                    continue;
                }
                // Only exact installed guest package names; role names are Strings too.
                if (BPackageManager.get().isInstalled(value, BClient.getUserId())) {
                    args[i] = host;
                }
            }
        }

        @Override
        protected Object beforeHook(Object[] args) {
            rewrite(args);
            try {
                return NativeCalls.call(SERVICE, method, args);
            } catch (Throwable t) {
                Log.w(TAG, "real call " + SERVICE + "/" + method + " failed", t);
                return voidMethod ? null : defaultValue();
            }
        }

        @Override
        protected boolean returnsNullResult() {
            // void methods must claim the null result.
            return voidMethod;
        }

        private Object defaultValue() {
            // Type-correct defaults; forwarding the guest package would throw SecurityException.
            return "getRoleHoldersAsUser".equals(method) ? Collections.emptyList() : Boolean.FALSE;
        }
    }
}
