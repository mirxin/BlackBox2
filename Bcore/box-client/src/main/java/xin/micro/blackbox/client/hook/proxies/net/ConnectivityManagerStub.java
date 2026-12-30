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
package xin.micro.blackbox.client.hook.proxies.net;

import android.content.Context;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

// IConnectivityManager hooks: rewrite the exact guest package name, then ask the real service.
public final class ConnectivityManagerStub {
    private static final String TAG = "ConnectivityManagerStub";
    private static final String DESCRIPTOR = "android.net.IConnectivityManager";
    private static final String SERVICE = Context.CONNECTIVITY_SERVICE;

    private ConnectivityManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; connectivity hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            add(hooks, "getDefaultNetworkCapabilitiesForUser");
            add(hooks, "getNetworkCapabilities");
            add(hooks, "requestRouteToHostAddress");
            add(hooks, "requestNetwork");
            add(hooks, "pendingRequestForNetwork");
            add(hooks, "listenForNetwork");
            add(hooks, "pendingListenForNetwork");
            add(hooks, "registerConnectivityDiagnosticsCallback");

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // Registration must not break HookManager.init().
            Log.e(TAG, "unable to register connectivity hooks", t);
        }
    }

    private static void add(Map<String, BinderMethodHook> hooks, String methodName) {
        hooks.put(methodName, new RewriteCallingPackageHook(methodName));
    }

    static final class RewriteCallingPackageHook extends BinderMethodHook {

        private final String methodName;

        RewriteCallingPackageHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            // Exact guest package only, so attributionTag strings are not touched.
            MethodParameterUtils.replaceGuestCallingPackage(args);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // Real service may return null (no active network); rewrite must still hold.
            return true;
        }
    }
}
