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
package xin.micro.blackbox.client.hook.proxies.appwidget;

import android.os.Bundle;
import android.util.Log;

import java.lang.reflect.Array;
import java.lang.reflect.Method;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/** IAppWidgetService: truncates widget APIs; only the few forwarded entries rewrite package names. */
public final class AppWidgetManagerStub {

    private static final String TAG = "AppWidgetManagerStub";
    private static final String DESCRIPTOR = "com.android.internal.appwidget.IAppWidgetService";
    private static final String SERVICE = "appwidget";
    private static final String[] TRUNCATED = {
            "startListening",
            "stopListening",
            "allocateAppWidgetId",
            "deleteAppWidgetId",
            "deleteHost",
            "deleteAllHosts",
            "getAppWidgetViews",
            "getAppWidgetIdsForHost",
            "createAppWidgetConfigIntentSender",
            "updateAppWidgetIds",
            "updateAppWidgetOptions",
            "getAppWidgetOptions",
            "partiallyUpdateAppWidgetIds",
            "updateAppWidgetProvider",
            "notifyAppWidgetViewDataChanged",
            "getInstalledProvidersForProfile",
            "getAppWidgetInfo",
            "hasBindAppWidgetPermission",
            "setBindAppWidgetPermission",
            "bindAppWidgetId",
            "bindRemoteViewsService",
            // removed from newer AIDLs, still present on some ROMs
            "unbindRemoteViewsService",
            "getAppWidgetIds",
            "isBoundWidgetPackage",
    };

    private AppWidgetManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; appwidget hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            bindTruncatedHooks(hooks, interfaceClass);
            bindRewriteHooks(hooks, interfaceClass);

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // registration must not break HookManager.init()
            Log.e(TAG, "unable to register appwidget hooks", t);
        }
    }

    private static void bindTruncatedHooks(Map<String, BinderMethodHook> hooks,
                                           Class<?> interfaceClass) {
        for (String name : TRUNCATED) {
            final Method method = HookUtils.findMethod(interfaceClass, name);
            if (method == null) {
                Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
                continue;
            }
            hooks.put(name, new TruncatedHook(method));
        }
    }

    private static void bindRewriteHooks(Map<String, BinderMethodHook> hooks,
                                         Class<?> interfaceClass) {
        addRewriteHook(hooks, interfaceClass, "requestPinAppWidget");
        addRewriteHook(hooks, interfaceClass, "updateAppWidgetProviderInfo");
        addRewriteHook(hooks, interfaceClass, "noteAppWidgetTapped");
        // isRequestPinAppWidgetSupported has no package argument; NOT_HANDLED forwarding is equivalent.
    }

    private static void addRewriteHook(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                                       String name) {
        final Method method = HookUtils.findMethod(interfaceClass, name);
        if (method == null) {
            Log.i(TAG, DESCRIPTOR + " has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, new ReplaceAllPkgHook(name, method.getReturnType()));
    }

    /** Truncated value derived from the declared return type. */
    static final class TruncatedHook extends BinderMethodHook {

        private final boolean slice;
        private final Object value;

        TruncatedHook(Method method) {
            this.slice = ParceledListSliceCompat.isReturnParceledListSlice(method);
            this.value = slice ? null : defaultValue(method.getReturnType());
        }

        private static Object defaultValue(Class<?> type) {
            if (type == void.class || type == String.class) {
                return null;
            }
            if (type == boolean.class) {
                return Boolean.FALSE;
            }
            if (type == int.class) {
                return 0;
            }
            if (type == long.class) {
                return 0L;
            }
            if (type == short.class) {
                return (short) 0;
            }
            if (type == byte.class) {
                return (byte) 0;
            }
            if (type == char.class) {
                return (char) 0;
            }
            if (type == float.class) {
                return 0f;
            }
            if (type == double.class) {
                return 0d;
            }
            if (type.isArray()) {
                return Array.newInstance(type.getComponentType(), 0);
            }
            if (type == Bundle.class) {
                return new Bundle();
            }
            return null;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (!slice) {
                return value;
            }
            // built per call: create() can throw on old ROMs and must not abort registration
            try {
                return ParceledListSliceCompat.create(Collections.emptyList());
            } catch (Throwable t) {
                Log.w(TAG, "cannot build an empty ParceledListSlice, replying null", t);
                return null;
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /** replaceAllAppPkg + ask the real service; claims null only for void methods. */
    static final class ReplaceAllPkgHook extends BinderMethodHook {

        private final String method;
        private final boolean voidMethod;

        ReplaceAllPkgHook(String method, Class<?> returnType) {
            this.method = method;
            this.voidMethod = returnType == void.class;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceAllAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return voidMethod;
        }
    }
}
