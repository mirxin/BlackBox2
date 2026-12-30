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
package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.Intent;
import android.util.Log;

import java.lang.reflect.Method;
import java.lang.reflect.ParameterizedType;
import java.lang.reflect.Type;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

// IShortcutService: virtual packages get empty/benign values per declared return type;
// host/system calls go to the real service. Return shapes vary across releases:
// DIRECT, returning AndroidFuture, or void with a trailing AndroidFuture parameter.
public final class ShortcutManagerStub {
    private static final String TAG = "ShortcutManagerStub";
    private static final String DESCRIPTOR = "android.content.pm.IShortcutService";
    private static final String SERVICE = "shortcut";
    private static final String FUTURE_CLASS = "com.android.internal.infra.AndroidFuture";

    private ShortcutManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; shortcut hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            // Reads: answer empty/benign so the real service does not throw for virtual packages.
            hooks.put("getShortcuts", new EmptySliceIfVirtualHook(interfaceClass, "getShortcuts"));
            hooks.put("getShareTargets", new EmptySliceIfVirtualHook(interfaceClass, "getShareTargets"));
            hooks.put("hasShareTargets",
                    new ValueIfVirtualHook(interfaceClass, "hasShareTargets", Boolean.FALSE));
            hooks.put("getMaxShortcutCountPerActivity", new ValueIfVirtualHook(
                    interfaceClass, "getMaxShortcutCountPerActivity", 15));
            hooks.put("getRemainingCallCount", new ValueIfVirtualHook(
                    interfaceClass, "getRemainingCallCount", Integer.MAX_VALUE));
            hooks.put("getRateLimitResetTime", new ValueIfVirtualHook(
                    interfaceClass, "getRateLimitResetTime", 0L));
            hooks.put("getIconMaxDimensions", new ValueIfVirtualHook(
                    interfaceClass, "getIconMaxDimensions", 96));
            hooks.put("isRequestPinItemSupported", new ValueIfVirtualHook(
                    interfaceClass, "isRequestPinItemSupported", Boolean.TRUE));
            // Writes: pretend success without rewriting the package name.
            hooks.put("requestPinShortcut", new ValueIfVirtualHook(
                    interfaceClass, "requestPinShortcut", Boolean.TRUE));
            hooks.put("setDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "setDynamicShortcuts", Boolean.TRUE));
            hooks.put("addDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "addDynamicShortcuts", Boolean.TRUE));
            hooks.put("updateShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "updateShortcuts", Boolean.TRUE));
            hooks.put("pushDynamicShortcut", new ValueIfVirtualHook(
                    interfaceClass, "pushDynamicShortcut", null));
            hooks.put("reportShortcutUsed", new ValueIfVirtualHook(
                    interfaceClass, "reportShortcutUsed", null));
            hooks.put("removeDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "removeDynamicShortcuts", null));
            hooks.put("removeAllDynamicShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "removeAllDynamicShortcuts", null));
            hooks.put("disableShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "disableShortcuts", null));
            hooks.put("enableShortcuts", new ValueIfVirtualHook(
                    interfaceClass, "enableShortcuts", null));
            hooks.put("createShortcutResultIntent",
                    new CreateShortcutResultIntentHook(interfaceClass));
            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register shortcut hooks", t);
        }
    }

    // Never wrap in AndroidFuture unless the declared return type is AndroidFuture; the codec
    // writes the reply according to the declared type.
    private static Mode modeOf(Method method) {
        final Class<?> returnType = method.getReturnType();
        if (isFutureType(returnType)) {
            return Mode.FUTURE_RETURN;
        }
        final Class<?>[] params = method.getParameterTypes();
        if (returnType == void.class && params.length > 0
                && isFutureType(params[params.length - 1])) {
            return Mode.FUTURE_PARAM;
        }
        return Mode.DIRECT;
    }

    private static boolean isFutureType(Class<?> type) {
        return type != null && FUTURE_CLASS.equals(type.getName());
    }

    // Must throw on failure: returning the raw value would be encoded as AndroidFuture.
    private static Object futureOf(Object value) {
        if (FutureApi.TYPE != null) {
            try {
                if (FutureApi.COMPLETED_FUTURE != null) {
                    final Object future = FutureApi.COMPLETED_FUTURE.invoke(null, value);
                    if (future != null) {
                        return future;
                    }
                }
                final Object future = FutureApi.TYPE.getDeclaredConstructor().newInstance();
                FutureApi.COMPLETE.invoke(future, value);
                return future;
            } catch (Throwable t) {
                throw new IllegalStateException("cannot build AndroidFuture", t);
            }
        }
        throw new IllegalStateException("AndroidFuture is not available");
    }

    // The future param is decoded from the caller and completes its callback; throw on failure.
    private static void completeFuture(Object[] args, Object value) {
        final Object future = args != null && args.length > 0 ? args[args.length - 1] : null;
        if (future == null) {
            throw new IllegalStateException("missing AndroidFuture argument");
        }
        try {
            if (FutureApi.COMPLETE != null && FutureApi.TYPE != null
                    && FutureApi.TYPE.isInstance(future)) {
                FutureApi.COMPLETE.invoke(future, value);
                return;
            }
            final Method complete = future.getClass().getMethod("complete", Object.class);
            complete.setAccessible(true);
            complete.invoke(future, value);
        } catch (Throwable t) {
            throw new IllegalStateException("cannot complete AndroidFuture", t);
        }
    }

    // Scan all String args: callingPackage is arg 0, but the target package is elsewhere.
    private static boolean targetsVirtualPackage(Object[] args) {
        if (args == null) {
            return false;
        }
        try {
            final String host = ClientCore.getInstance().getHostPackageName();
            final int userId = BClient.getUserId();
            for (Object arg : args) {
                if (!(arg instanceof String)) {
                    continue;
                }
                final String value = (String) arg;
                if (value.isEmpty() || value.equals(host)) {
                    continue;
                }
                if (BPackageManager.get().isInstalled(value, userId)) {
                    return true;
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "cannot resolve package ownership, forward to the real service", t);
        }
        return false;
    }

    private static String guestLabel() {
        final String pkg = BClient.getVPackageName();
        return pkg != null ? pkg : "virtual";
    }

    private enum Mode {
        DIRECT,
        FUTURE_RETURN,
        FUTURE_PARAM
    }

    // AndroidFuture is @hide; resolve once via reflection.
    private static final class FutureApi {
        static final Class<?> TYPE;
        static final Method COMPLETED_FUTURE;
        static final Method COMPLETE;

        static {
            Class<?> type = null;
            Method completedFuture = null;
            Method complete = null;
            try {
                type = Class.forName(FUTURE_CLASS);
                completedFuture = type.getMethod("completedFuture", Object.class);
                complete = type.getMethod("complete", Object.class);
            } catch (Throwable t) {
                Log.w(TAG, "AndroidFuture unavailable on this platform", t);
                type = null;
                completedFuture = null;
                complete = null;
            }
            TYPE = type;
            COMPLETED_FUTURE = completedFuture;
            COMPLETE = complete;
        }

        private FutureApi() {
        }
    }

    // returnsNullResult is always true: void/null/FUTURE_PARAM results must be claimed.
    abstract static class ShortcutHook extends BinderMethodHook {
        private final String name;
        private final Mode mode;
        // FUTURE_PARAM with a generic String argument must complete with a String.
        private final boolean futureParamIsString;

        ShortcutHook(Class<?> interfaceClass, String name) {
            this.name = name;
            final Method method = HookUtils.findMethod(interfaceClass, name);
            if (method == null) {
                Log.w(TAG, "no " + name + " on IShortcutService; hook will never match");
            }
            this.mode = method == null ? Mode.DIRECT : modeOf(method);
            this.futureParamIsString = method != null
                    && mode == Mode.FUTURE_PARAM && takesStringFuture(method);
        }

        private static boolean takesStringFuture(Method method) {
            final Type[] generics = method.getGenericParameterTypes();
            if (generics.length == 0) {
                return false;
            }
            final Type last = generics[generics.length - 1];
            if (!(last instanceof ParameterizedType)) {
                return false;
            }
            final Type[] arguments = ((ParameterizedType) last).getActualTypeArguments();
            return arguments.length == 1 && arguments[0] == String.class;
        }

        protected abstract Object virtualValue(Object[] args);

        @Override
        protected Object beforeHook(Object[] args) {
            if (!targetsVirtualPackage(args)) {
                return NativeCalls.callUnchecked(SERVICE, name, args);
            }
            final Object value = virtualValue(args);
            switch (mode) {
                case FUTURE_RETURN:
                    return futureOf(value);
                case FUTURE_PARAM:
                    completeFuture(args, futureParamIsString && value != null
                            && !(value instanceof String) ? String.valueOf(value) : value);
                    return null;
                case DIRECT:
                default:
                    return value;
            }
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class EmptySliceIfVirtualHook extends ShortcutHook {
        EmptySliceIfVirtualHook(Class<?> interfaceClass, String name) {
            super(interfaceClass, name);
        }

        @Override
        protected Object virtualValue(Object[] args) {
            try {
                return ParceledListSliceCompat.create(Collections.emptyList());
            } catch (Throwable t) {
                throw new IllegalStateException("cannot build an empty ParceledListSlice", t);
            }
        }
    }

    static final class ValueIfVirtualHook extends ShortcutHook {
        private final Object value;

        ValueIfVirtualHook(Class<?> interfaceClass, String name, Object value) {
            super(interfaceClass, name);
            this.value = value;
        }

        @Override
        protected Object virtualValue(Object[] args) {
            return value;
        }
    }

    static final class CreateShortcutResultIntentHook extends ShortcutHook {
        CreateShortcutResultIntentHook(Class<?> interfaceClass) {
            super(interfaceClass, "createShortcutResultIntent");
        }

        @Override
        protected Object virtualValue(Object[] args) {
            final Intent intent = new Intent();
            intent.putExtra(Intent.EXTRA_SHORTCUT_ID, "blackbox-virtual");
            intent.putExtra("android.intent.extra.shortcut.NAME", guestLabel());
            return intent;
        }
    }
}
