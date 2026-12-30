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

import android.content.ComponentName;
import android.content.pm.ActivityInfo;
import android.content.pm.ResolveInfo;
import android.os.Build;
import android.util.Log;

import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.HookUtils;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

// ILauncherApps: virtual-package queries are answered from BPackageManager;
// everything else is forwarded with callingPackage (args[0]) rewritten to the host.
public final class LauncherAppsStub {

    private static final String TAG = "LauncherAppsStub";
    private static final String DESCRIPTOR = "android.content.pm.ILauncherApps";
    private static final String SERVICE = "launcherapps";

    private LauncherAppsStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; launcher apps hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getLauncherActivities", new GetLauncherActivitiesHook());
            hooks.put("resolveLauncherActivityInternal", new ResolveLauncherActivityHook());
            hooks.put("isPackageEnabled", new IsPackageEnabledHook());
            hooks.put("isActivityEnabled", new IsActivityEnabledHook());
            hooks.put("getApplicationInfo", new GetApplicationInfoHook());
            hooks.put("shouldHideFromSuggestions", new HideFromSuggestionsHook());

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            Log.e(TAG, "unable to register launcher apps hooks", t);
        }
    }

    private static List<ResolveInfo> queryLauncherActivities(String packageName) {
        final android.content.Intent intent = new android.content.Intent(
                android.content.Intent.ACTION_MAIN);
        intent.addCategory(android.content.Intent.CATEGORY_LAUNCHER);
        intent.setPackage(packageName);
        return BPackageManager.get().queryIntentActivities(intent, 0, null, BClient.getUserId());
    }

    // Android 12+: ParceledListSlice<LauncherActivityInfoInternal>.
    private static Object buildLauncherActivityInfoList(List<ResolveInfo> activities) {
        try {
            final Class<?> internalClass = Class.forName(
                    "android.content.pm.LauncherActivityInfoInternal");
            final Class<?> incrementalClass = Class.forName(
                    "android.content.pm.IncrementalStatesInfo");
            final android.os.UserHandle user = android.os.Process.myUserHandle();
            final List<Object> list = new ArrayList<>(activities.size());
            for (ResolveInfo resolveInfo : activities) {
                final ActivityInfo info = resolveInfo.activityInfo;
                if (info == null) {
                    continue;
                }
                final Object internal = newLauncherActivityInfo(internalClass, incrementalClass,
                        info, user);
                if (internal != null) {
                    list.add(internal);
                }
            }
            if (list.isEmpty()) {
                return null;
            }
            return ParceledListSliceCompat.create(list);
        } catch (Throwable t) {
            return null;
        }
    }

    private static Object newLauncherActivityInfo(Class<?> internalClass, Class<?> incrementalClass,
                                                  ActivityInfo info, android.os.UserHandle user) {
        // Android 12+: (ActivityInfo, IncrementalStatesInfo, UserHandle, boolean)
        try {
            final Object incremental = incrementalClass.getConstructor(int.class).newInstance(0);
            return internalClass.getConstructor(ActivityInfo.class, incrementalClass,
                            android.os.UserHandle.class, boolean.class)
                    .newInstance(info, incremental, user, false);
        } catch (Throwable ignored) {
            // Try older signatures.
        }
        // Android 10~11: (ActivityInfo, UserHandle)
        try {
            return internalClass.getConstructor(ActivityInfo.class, android.os.UserHandle.class)
                    .newInstance(info, user);
        } catch (Throwable ignored) {
            // Try older signatures.
        }
        // Android 8~9: (ActivityInfo, UserHandle, boolean)
        try {
            return internalClass.getConstructor(ActivityInfo.class, android.os.UserHandle.class,
                    boolean.class).newInstance(info, user, false);
        } catch (Throwable ignored) {
            return null;
        }
    }

    private static Object firstOf(Object slice) {
        final List<?> list = ParceledListSliceCompat.getList(slice);
        return list == null || list.isEmpty() ? null : list.get(0);
    }

    // Skips args[0] callingPackage; returns the first arg naming an installed virtual package.
    private static String virtualTarget(Object[] args) {
        if (args == null) {
            return null;
        }
        for (int i = 1; i < args.length; i++) {
            if (!(args[i] instanceof String)) {
                continue;
            }
            final String value = (String) args[i];
            if (HookUtils.isVirtualPackage(value)) {
                return value;
            }
        }
        return null;
    }

    // Rewrites only args[0] callingPackage; target package args must stay intact for dispatch.
    private static Object forward(String methodName, Object[] args) {
        rewriteCallingPackage(args);
        return NativeCalls.callQuietly(SERVICE, methodName, args);
    }

    private static void rewriteCallingPackage(Object[] args) {
        if (args == null || args.length == 0 || !(args[0] instanceof String)) {
            return;
        }
        final String host = ClientCore.getInstance().getHostPackageName();
        final String calling = (String) args[0];
        if (!host.equals(calling) && HookUtils.isVirtualPackage(calling)) {
            args[0] = host;
        }
    }

    private static int flagsIndex(Object[] args) {
        if (args == null) {
            return 0;
        }
        for (Object arg : args) {
            if (arg instanceof Integer) {
                return (Integer) arg;
            }
        }
        return 0;
    }

    // S+ slice elements are LauncherActivityInfoInternal; older ones are ResolveInfo.
    // Always returns a non-null slice when the virtual package is targeted.
    static final class GetLauncherActivitiesHook extends BinderMethodHook {
        private static final String METHOD = "getLauncherActivities";

        @Override
        protected Object beforeHook(Object[] args) {
            final String packageName = virtualTarget(args);
            if (packageName == null) {
                return forward(METHOD, args);
            }
            final List<ResolveInfo> activities = queryLauncherActivities(packageName);
            if (activities == null || activities.isEmpty()) {
                return ParceledListSliceCompat.create(Collections.emptyList());
            }
            if (Build.VERSION.SDK_INT < Build.VERSION_CODES.S) {
                return ParceledListSliceCompat.create(new ArrayList<>(activities));
            }
            final Object internal = buildLauncherActivityInfoList(activities);
            if (internal != null) {
                return internal;
            }
            return ParceledListSliceCompat.create(Collections.emptyList());
        }

        @Override
        protected boolean returnsNullResult() {
            // The forward branch may return null; claim so it is not forwarded twice.
            return true;
        }
    }

    static final class ResolveLauncherActivityHook extends BinderMethodHook {
        private static final String METHOD = "resolveLauncherActivityInternal";

        @Override
        protected Object beforeHook(Object[] args) {
            final ComponentName component = HookUtils.firstComponent(args);
            if (component == null || !HookUtils.isVirtualPackage(component.getPackageName())) {
                return forward(METHOD, args);
            }
            final ActivityInfo info = BPackageManager.get().getActivityInfo(component, 0,
                    BClient.getUserId());
            if (info == null) {
                return null;
            }
            final ResolveInfo resolveInfo = new ResolveInfo();
            resolveInfo.activityInfo = info;
            final Object internal = buildLauncherActivityInfoList(
                    Collections.singletonList(resolveInfo));
            return internal != null ? firstOf(internal) : null;
        }

        @Override
        protected boolean returnsNullResult() {
            // null is a valid answer for a missing virtual activity; must claim.
            return true;
        }
    }

    static final class IsPackageEnabledHook extends BinderMethodHook {
        private static final String METHOD = "isPackageEnabled";

        @Override
        protected Object beforeHook(Object[] args) {
            if (virtualTarget(args) != null) {
                return Boolean.TRUE;
            }
            final Object result = forward(METHOD, args);
            // Do not forward the guest callingPackage again on failure.
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class IsActivityEnabledHook extends BinderMethodHook {
        private static final String METHOD = "isActivityEnabled";

        @Override
        protected Object beforeHook(Object[] args) {
            final ComponentName component = HookUtils.firstComponent(args);
            if (component != null && HookUtils.isVirtualPackage(component.getPackageName())) {
                return BPackageManager.get().getActivityInfo(component, 0,
                        BClient.getUserId()) != null;
            }
            final Object result = forward(METHOD, args);
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class GetApplicationInfoHook extends BinderMethodHook {
        private static final String METHOD = "getApplicationInfo";

        @Override
        protected Object beforeHook(Object[] args) {
            final String packageName = virtualTarget(args);
            if (packageName != null) {
                final int flags = flagsIndex(args);
                return BPackageManager.get().getApplicationInfo(packageName, flags,
                        BClient.getUserId());
            }
            return forward(METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // shouldHideFromSuggestions(packageName, UserHandle): always true.
    static final class HideFromSuggestionsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return Boolean.TRUE;
        }
    }
}
