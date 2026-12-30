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
package xin.micro.blackbox.client.hook.proxies.appos;

import android.app.AppOpsManager;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.ReplaceFirstPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.utils.compat.BuildCompat;

// IAppOpsService: rewrite (uid, package) arguments to host identity, then ask the real service.
public final class AppOpsManagerStub {

    static final String DESCRIPTOR = "com.android.internal.app.IAppOpsService";
    static final String SERVICE = "appops";
    // @hide AttributionSource class name, compared by name only.
    static final String ATTRIBUTION_SOURCE = "android.content.AttributionSource";
    private static final String TAG = "AppOpsManagerStub";

    private AppOpsManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; appops hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            bindHooks(hooks, interfaceClass, SERVICE, DESCRIPTOR);

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register appops hooks", t);
        }
    }

    // Shared with SmtOpsManagerStub, which is another IAppOpsService implementation.
    public static void bindHooks(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                                 String service, String descriptor) {
        put(hooks, interfaceClass, "checkAudioOperation",
                new UidPackageHook(service, "checkAudioOperation", 3));
        put(hooks, interfaceClass, "checkPackage", new UidPackageHook(service, "checkPackage", 1));
        put(hooks, interfaceClass, "getOpsForPackage",
                new UidPackageHook(service, "getOpsForPackage", 1));
        put(hooks, interfaceClass, "resetAllModes", new ResetAllModesHook(service));

        for (String name : new String[]{"checkOperation", "checkOperationRaw"}) {
            put(hooks, interfaceClass, name,
                    new AllFilesAccessAppOpHook(service, descriptor, name, 0, 2, Kind.CHECK));
        }
        put(hooks, interfaceClass, "startOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "startOperation", 1, 3, Kind.NOTE));
        put(hooks, interfaceClass, "finishOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "finishOperation", 1, 3, Kind.FINISH));
        put(hooks, interfaceClass, "noteOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "noteOperation", 0, 2, Kind.NOTE));

        // *ForDevice variants from Android 12/13; kept for older devices.
        for (String name : new String[]{"checkOperationForDevice", "checkOperationRawForDevice"}) {
            put(hooks, interfaceClass, name,
                    new AllFilesAccessAppOpHook(service, descriptor, name, 0, 2, Kind.CHECK));
        }
        put(hooks, interfaceClass, "noteOperationForDevice",
                new AllFilesAccessAppOpHook(service, descriptor, "noteOperationForDevice", 0, 2,
                        Kind.NOTE));
        put(hooks, interfaceClass, "startOperationForDevice",
                new AllFilesAccessAppOpHook(service, descriptor, "startOperationForDevice", 1, 3,
                        Kind.NOTE));
        put(hooks, interfaceClass, "finishOperationForDevice",
                new AllFilesAccessAppOpHook(service, descriptor, "finishOperationForDevice", 1, 3,
                        Kind.FINISH));

        // Proxy op family: first arg is an AttributionSource, not a package name (pkgIndex -1).
        put(hooks, interfaceClass, "noteProxyOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "noteProxyOperation", 0, -1,
                        Kind.NOTE_ALWAYS));
        put(hooks, interfaceClass, "startProxyOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "startProxyOperation", 0, -1,
                        Kind.NOTE_ALWAYS));
        put(hooks, interfaceClass, "finishProxyOperation",
                new AllFilesAccessAppOpHook(service, descriptor, "finishProxyOperation", 0, -1,
                        Kind.FINISH));

        if (BuildCompat.isR()) {
            for (String name : new String[]{
                    "reportRuntimeAppOpAccessMessageAndGetConfig",
                    "startWatchingAsyncNoted",
                    "extractAsyncOps"}) {
                put(hooks, interfaceClass, name, new ReplaceFirstPkgHook(service, name));
            }
        }
    }

    static void put(Map<String, BinderMethodHook> hooks, Class<?> interfaceClass,
                    String name, BinderMethodHook hook) {
        if (HookUtils.findMethod(interfaceClass, name) == null) {
            Log.i(TAG, "interface has no " + name + " on this ROM, skip");
            return;
        }
        hooks.put(name, hook);
    }

    // The real service checks uid and package together; rewrite both, not just packageName.
    static void rewriteAttributionSource(Object[] args) {
        if (args == null) {
            return;
        }
        for (Object arg : args) {
            if (arg == null || !ATTRIBUTION_SOURCE.equals(arg.getClass().getName())) {
                continue;
            }
            try {
                final Field stateField = arg.getClass().getDeclaredField("mAttributionSourceState");
                stateField.setAccessible(true);
                final Object state = stateField.get(arg);
                replaceAttributionSourceState(state);
                return;
            } catch (Throwable t) {
                Log.w(TAG, "unable to rewrite AttributionSource: " + t);
                return;
            }
        }
    }

    private static void replaceAttributionSourceState(Object state) {
        if (state == null) {
            return;
        }
        if (state.getClass().isArray()) {
            for (Object item : (Object[]) state) {
                replaceAttributionSourceState(item);
            }
            return;
        }
        try {
            final Field uidField = state.getClass().getDeclaredField("uid");
            uidField.setAccessible(true);
            uidField.setInt(state, Process.myUid());

            final Field pkgField = state.getClass().getDeclaredField("packageName");
            pkgField.setAccessible(true);
            pkgField.set(state, ClientCore.getInstance().getHostPackageName());

            try {
                final Field nextField = state.getClass().getDeclaredField("next");
                nextField.setAccessible(true);
                replaceAttributionSourceState(nextField.get(state));
            } catch (NoSuchFieldException ignored) {
                // Older versions have no next field.
            }
        } catch (Throwable t) {
            Log.w(TAG, "unable to rewrite AttributionSourceState: " + t);
        }
    }

    // pkgIndex is the package arg; the uid is at pkgIndex - 1 when that arg is an Integer.
    static void replaceUidAndPackage(Object[] args, int pkgIndex) {
        if (args == null || pkgIndex < 0 || pkgIndex >= args.length) {
            return;
        }
        args[pkgIndex] = ClientCore.getInstance().getHostPackageName();
        int uidIndex = pkgIndex - 1;
        if (uidIndex >= 0 && args[uidIndex] instanceof Integer) {
            args[uidIndex] = Process.myUid();
        }
    }

    enum Kind {
        CHECK,
        NOTE,
        FINISH,
        NOTE_ALWAYS
    }

    static final class UidPackageHook extends BinderMethodHook {
        private final String service;
        private final String method;
        private final int pkgIndex;

        UidPackageHook(String service, String method, int pkgIndex) {
            this.service = service;
            this.method = method;
            this.pkgIndex = pkgIndex;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            replaceUidAndPackage(args, pkgIndex);
            return NativeCalls.callQuietly(service, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // Non-void: claim failures so the un-rewritten guest identity is never forwarded.
            return true;
        }
    }

    // resetAllModes(int reqUserId, String reqPackageName): changes state, so rewrite both args.
    static final class ResetAllModesHook extends BinderMethodHook {
        private static final String METHOD = "resetAllModes";
        private final String service;

        ResetAllModesHook(String service) {
            this.service = service;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                if (args.length > 0) {
                    args[0] = 0;
                }
                if (args.length > 1) {
                    args[1] = ClientCore.getInstance().getHostPackageName();
                }
            }
            return NativeCalls.callQuietly(service, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // void method: claim the null result.
            return true;
        }
    }

    // Allows MANAGE_EXTERNAL_STORAGE ops; otherwise rewrites uid/package to host identity.
    // note*/start* return types vary across versions (int / SyncNotedAppOp), dispatched at runtime.
    static final class AllFilesAccessAppOpHook extends BinderMethodHook {

        private final String service;
        private final String descriptor;
        private final String method;
        private final int opIndex;
        // Package arg index; negative means unknown (proxy op family).
        private final int pkgIndex;
        private final Kind kind;
        private volatile Class<?> returnType;

        AllFilesAccessAppOpHook(String service, String descriptor, String method,
                                int opIndex, int pkgIndex, Kind kind) {
            this.service = service;
            this.descriptor = descriptor;
            this.method = method;
            this.opIndex = opIndex;
            this.pkgIndex = pkgIndex;
            this.kind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (kind == Kind.NOTE_ALWAYS) {
                // Proxy ops are always allowed, but keep the real op code.
                Object noted = buildAllowedNote(opCode(args));
                return noted != null ? noted : NativeCalls.callQuietly(service, method, args);
            }
            if (AllFilesAccess.isManageExternalStorageOp(args, opIndex)) {
                switch (kind) {
                    case CHECK:
                        return AppOpsManager.MODE_ALLOWED;
                    case NOTE: {
                        Object noted = buildAllowedNote(AllFilesAccess.OP_MANAGE_EXTERNAL_STORAGE);
                        if (noted != null) {
                            return noted;
                        }
                        break;
                    }
                    case FINISH:
                        // void method: local success, never forwarded.
                        return null;
                    default:
                        break;
                }
            }
            rewriteAttributionSource(args);
            replaceUidAndPackage(args, pkgIndex);
            return NativeCalls.callQuietly(service, method, args);
        }

        @Override
        protected boolean returnsNullResult() {
            // Both FINISH truncation and swallowed real-call null must be claimed.
            return true;
        }

        private int opCode(Object[] args) {
            if (args == null || opIndex < 0 || opIndex >= args.length) {
                return -1;
            }
            Object value = args[opIndex];
            return value instanceof Integer ? (Integer) value : -1;
        }

        private Object buildAllowedNote(int opCode) {
            final Class<?> type = returnType();
            if (type == void.class) {
                return null;
            }
            if (type == int.class || type == Integer.class) {
                return AppOpsManager.MODE_ALLOWED;
            }
            if (type == boolean.class || type == Boolean.class) {
                return Boolean.TRUE;
            }
            return AllFilesAccess.newAllowedSyncNotedAppOp(opCode, null, null);
        }

        private Class<?> returnType() {
            Class<?> cached = returnType;
            if (cached != null) {
                return cached;
            }
            try {
                Class<?> iface = NativeCalls.interfaceOf(descriptor);
                if (iface != null) {
                    for (Method candidate : iface.getMethods()) {
                        if (candidate.getName().equals(method)) {
                            cached = candidate.getReturnType();
                            break;
                        }
                    }
                }
            } catch (Throwable ignored) {
                // Resolution failure falls back to void.
            }
            if (cached == null) {
                cached = void.class;
            }
            returnType = cached;
            return cached;
        }
    }
}
