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
package xin.micro.blackbox.client.hook.proxies.gms;

import android.os.IBinder;
import android.util.Log;

import java.lang.reflect.Field;
import java.util.HashMap;
import java.util.Map;

import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/** GMS broker ("gms"): rewrites package arguments and GetServiceRequest.packageName to the host. */
public final class GmsServiceStub {
    private static final String TAG = "GmsServiceStub";

    private static final String SERVICE = "gms";

    private static final String METHOD_GET_SERVICE = "getService";

    private GmsServiceStub() {
    }

    public static void register() {
        final String descriptor = brokerDescriptor();
        if (descriptor == null) {
            Log.w(TAG, "no gms binder / no interface descriptor; gms hooks stay un-installed");
            return;
        }
        final Class<?> interfaceClass = NativeCalls.interfaceOf(descriptor);
        if (interfaceClass == null) {
            // broker class lives in GMS's own classloader, not on the boot classpath
            Log.w(TAG, "cannot resolve " + descriptor + "; gms hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put(METHOD_GET_SERVICE, new GetServiceHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(descriptor, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register gms hooks", t);
        }
    }

    /** Interface descriptor of the gms binder, resolved at runtime; null skips registration. */
    private static String brokerDescriptor() {
        try {
            final IBinder binder = ServiceManager.getService.call(SERVICE);
            if (binder == null) {
                return null;
            }
            final String descriptor = binder.getInterfaceDescriptor();
            return descriptor == null || descriptor.isEmpty() ? null : descriptor;
        } catch (Throwable t) {
            Log.w(TAG, "unable to read the gms interface descriptor", t);
            return null;
        }
    }

    private static void setPackageName(Object request) {
        try {
            final Field field = request.getClass().getDeclaredField("packageName");
            field.setAccessible(true);
            field.set(request, ClientCore.getInstance().getHostPackageName());
        } catch (Throwable ignored) {
            // field name varies across GMS versions; the string rewrite still applies
        }
    }

    /** getService(...): rewrites installed package strings, then GetServiceRequest.packageName. */
    static final class GetServiceHook extends BinderMethodHook {

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceAllAppPkg(args);
            if (args != null) {
                for (Object arg : args) {
                    if (arg != null && arg.getClass().getName().contains("GetServiceRequest")) {
                        setPackageName(arg);
                    }
                }
            }
            return NativeCalls.callQuietly(SERVICE, METHOD_GET_SERVICE, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // getService is commonly void; null must count as claimed
            return true;
        }
    }
}
