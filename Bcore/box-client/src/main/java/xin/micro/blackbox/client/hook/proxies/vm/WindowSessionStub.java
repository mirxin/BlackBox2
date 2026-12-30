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
package xin.micro.blackbox.client.hook.proxies.vm;

import android.os.Build;
import android.os.IBinder;
import android.util.Log;
import android.view.WindowManager;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.AidlParcelCodec;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;

/**
 * {@code IWindowSession} hooks: rewrite {@code LayoutParams} then call the real session binder
 * with the same args, so out params and results are written back into the reply.
 */
public final class WindowSessionStub {
    private static final String TAG = "WindowSessionStub";
    private static final String DESCRIPTOR = "android.view.IWindowSession";

    private WindowSessionStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; window session hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            final Map<String, int[]> outParams = new HashMap<>();
            addHook(interfaceClass, hooks, outParams, "addToDisplay");
            addHook(interfaceClass, hooks, outParams, "addToDisplayAsUser");
            addHook(interfaceClass, hooks, outParams, "addToDisplayWithoutInputChannel");
            addHook(interfaceClass, hooks, outParams, "relayout");
            addHook(interfaceClass, hooks, outParams, "grantInputChannel");

            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, hooks, outParams));
        } catch (Throwable t) {
            // Registration must not break HookManager.init().
            Log.e(TAG, "unable to register window session hooks", t);
        }
    }

    // Layouts change across Android versions; unknown counts skip the hook rather than misdecode.
    private static void addHook(Class<?> interfaceClass, Map<String, BinderMethodHook> hooks,
                                Map<String, int[]> outParams, String methodName) {
        final Method method = HookUtils.findMethod(interfaceClass, methodName);
        if (method == null) {
            Log.w(TAG, DESCRIPTOR + " has no " + methodName + "; hook stays un-installed");
            return;
        }
        final int[] directions = directionsOf(methodName, method.getParameterTypes());
        if (directions == null) {
            Log.w(TAG, "unknown parameter layout for " + methodName + "("
                    + method.getParameterCount() + " params); hook stays un-installed");
            return;
        }
        hooks.put(methodName, new WindowParamsHook(methodName));
        outParams.put(methodName, directions);
    }

    // Per-version IWindowSession parameter layouts (AOSP 12 .. 17 QPR2). All-IN decoding is never
    // safe: out params read as in give null objects, a real call adds the window, and the
    // fallback forward hits ADD_DUPLICATE_ADD.
    private static int[] directionsOf(String methodName, Class<?>[] types) {
        final int count = types.length;
        switch (methodName) {
            case "addToDisplay":
                if (count == 8) return inOut(5, 3);   // 12 / 13
                if (count == 10) return inOut(5, 5);  // 14 ~ 16
                if (count == 7) return inOut(5, 2);   // 16 QPR1+
                if (count == 5) return inOut(5, 0);   // 17 QPR2 (AddWindowResult return value)
                return null;
            case "addToDisplayAsUser":
                if (count == 9) return inOut(6, 3);   // 12 / 13
                if (count == 11) return inOut(6, 5);  // 14 ~ 16
                if (count == 8) return inOut(6, 2);   // 16 QPR1+
                if (count == 6) return inOut(6, 0);   // 17 QPR2
                return null;
            case "addToDisplayWithoutInputChannel":
                if (count == 5) return inOut(4, 1);   // 12 / 13 / 16 QPR1+
                if (count == 7) return inOut(4, 3);   // 14 ~ 16
                return null;
            case "relayout":
                if (count == 13) return inOut(7, 6);  // 12
                if (count == 12) return inOut(6, 6);  // 13
                if (count == 14) return inOut(8, 6);  // 14
                if (count == 9) return inOut(8, 1);   // 15 / 16
                if (count == 10) {
                    // 16 QPR1+: out RelayoutResult, out SurfaceControl (8 IN + 2 OUT).
                    // 17: in SurfaceControl, out RelayoutResult (9 IN + 1 OUT).
                    for (int i = count - 1; i >= 0; i--) {
                        if ("android.view.WindowRelayoutResult".equals(types[i].getName())) {
                            return i == count - 2 ? inOut(8, 2) : inOut(9, 1);
                        }
                    }
                    return null;
                }
                return null;
            case "grantInputChannel":
                if (count == 8) return inOut(7, 1);   // 12
                if (count == 10) return inOut(9, 1);  // 13
                if (count == 12) return inOut(11, 1); // 14 ~ 16
                if (count == 11) return inOut(11, 0); // 16 QPR2 (InputChannel return value)
                if (count == 1) return inOut(1, 0);   // 17
                return null;
            default:
                return null;
        }
    }

    private static int[] inOut(int inCount, int outCount) {
        final int[] directions = new int[inCount + outCount];
        for (int i = 0; i < directions.length; i++) {
            directions[i] = i < inCount ? AidlParcelCodec.DIR_IN : AidlParcelCodec.DIR_OUT;
        }
        return directions;
    }

    private static void rewriteParams(WindowManager.LayoutParams attrs) {
        attrs.packageName = ClientCore.getInstance().getHostPackageName();

        boolean drawOverlays = false;
        switch (attrs.type) {
            case WindowManager.LayoutParams.TYPE_PHONE:
            case WindowManager.LayoutParams.TYPE_PRIORITY_PHONE:
            case WindowManager.LayoutParams.TYPE_SYSTEM_ALERT:
            case WindowManager.LayoutParams.TYPE_SYSTEM_ERROR:
            case WindowManager.LayoutParams.TYPE_SYSTEM_OVERLAY:
            case WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY:
                drawOverlays = true;
                break;
            default:
                break;
        }
        // Legacy overlay types are rejected for targetSdk >= O; remap them.
        if (drawOverlays && Build.VERSION.SDK_INT >= Build.VERSION_CODES.O
                && vAppTargetSdk() >= Build.VERSION_CODES.O) {
            attrs.type = WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY;
        }
    }

    private static int vAppTargetSdk() {
        try {
            final android.app.Application application = BClient.getApplication();
            if (application != null && application.getApplicationInfo() != null) {
                return application.getApplicationInfo().targetSdkVersion;
            }
        } catch (Throwable ignored) {
            // fall through
        }
        return Build.VERSION_CODES.O;
    }

    // Read each call: the session can be recreated during the process lifetime.
    private static IBinder realSession() {
        try {
            final Object session = windowSessionField().get(null);
            if (session == null) {
                return null;
            }
            final IBinder binder = ((android.os.IInterface) session).asBinder();
            if (binder == null || !binder.isBinderAlive()) {
                return null;
            }
            return binder;
        } catch (Throwable t) {
            Log.w(TAG, "unable to read WindowManagerGlobal.sWindowSession", t);
            return null;
        }
    }

    private static Field windowSessionField() throws Exception {
        final Field field = Class.forName("android.view.WindowManagerGlobal")
                .getDeclaredField("sWindowSession");
        field.setAccessible(true);
        return field;
    }

    static final class WindowParamsHook extends BinderMethodHook {

        private final String methodName;

        // Only void grantInputChannel sets this when the nested real call returned null.
        private final ThreadLocal<Boolean> forwarded = new ThreadLocal<>();

        WindowParamsHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                for (Object arg : args) {
                    if (arg instanceof WindowManager.LayoutParams) {
                        rewriteParams((WindowManager.LayoutParams) arg);
                    }
                }
            }
            final IBinder session = realSession();
            if (session == null) {
                return null;
            }
            try {
                final Object result = NativeCalls.callOn(session, methodName, args);
                if (result != null) {
                    return result;
                }
                forwarded.set(Boolean.TRUE);
                return null;
            } catch (Throwable t) {
                // Must throw, not return null: the real call may have already added the window,
                // and a forward would hit ADD_DUPLICATE_ADD.
                Log.w(TAG, "nested real call " + methodName + " failed", t);
                throw new RuntimeException(methodName + " failed", t);
            }
        }

        @Override
        protected boolean returnsNullResult() {
            final boolean handled = Boolean.TRUE.equals(forwarded.get());
            forwarded.remove();
            return handled && "grantInputChannel".equals(methodName);
        }
    }
}
