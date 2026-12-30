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
package xin.micro.blackbox.client.hook.proxies.location;

import android.content.Context;
import android.location.Location;
import android.location.LocationManager;
import android.os.Build;
import android.os.SystemClock;
import android.util.Log;

import java.lang.reflect.Field;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;

import mirror.android.location.LocationRequestL;
import xin.micro.blackbox.client.ClientCore;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.AidlParcelCodec;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * {@code ILocationManager} hooks. With fake location on, requests are served locally; otherwise
 * the callingPackage argument at the method's AIDL index is rewritten to the host package.
 */
public final class LocationManagerStub {
    private static final String TAG = "LocationManagerStub";
    private static final String DESCRIPTOR = "android.location.ILocationManager";
    private static final String SERVICE = Context.LOCATION_SERVICE;

    private LocationManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; location hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("registerGnssStatusCallback", new ListenerHook(
                    "registerGnssStatusCallback", 1, ListenerKind.STATUS, true));
            hooks.put("unregisterGnssStatusCallback", new ListenerHook(
                    "unregisterGnssStatusCallback", -1, ListenerKind.STATUS, false));
            hooks.put("registerGnssNmeaCallback", new ListenerHook(
                    "registerGnssNmeaCallback", 1, ListenerKind.NMEA, true));
            hooks.put("unregisterGnssNmeaCallback", new ListenerHook(
                    "unregisterGnssNmeaCallback", -1, ListenerKind.NMEA, false));

            hooks.put("registerLocationListener", new LocationUpdatesHook(
                    "registerLocationListener", 3, true));
            hooks.put("unregisterLocationListener", new LocationUpdatesHook(
                    "unregisterLocationListener", -1, false));
            hooks.put("registerLocationPendingIntent", new SwallowWhenFakeHook(
                    "registerLocationPendingIntent", 3));
            hooks.put("unregisterLocationPendingIntent", new SwallowWhenFakeHook(
                    "unregisterLocationPendingIntent", -1));

            hooks.put("getLastLocation", new GetLastLocationHook());

            hooks.put("getAllProviders", new GetAllProvidersHook());
            hooks.put("getBestProvider", new GetBestProviderHook());
            hooks.put("isProviderEnabledForUser", new ProviderEnabledHook("isProviderEnabledForUser"));
            hooks.put("isLocationEnabledForUser", new LocationEnabledHook());
            hooks.put("getProviderProperties", new ProviderPropertiesHook());

            hooks.put("requestGeofence", new SwallowWhenFakeHook("requestGeofence", 2));
            hooks.put("removeGeofence", new SwallowWhenFakeHook("removeGeofence", -1));
            hooks.put("sendExtraCommand", new SendExtraCommandHook());
            hooks.put("setExtraLocationControllerPackageEnabled",
                    new SwallowWhenFakeHook("setExtraLocationControllerPackageEnabled", -1));

            hooks.put("addGnssMeasurementsListener", new SwallowWhenFakeHook(
                    "addGnssMeasurementsListener", 2));
            hooks.put("removeGnssMeasurementsListener", new SwallowWhenFakeHook(
                    "removeGnssMeasurementsListener", -1));
            hooks.put("addGnssNavigationMessageListener", new SwallowWhenFakeHook(
                    "addGnssNavigationMessageListener", 1));
            hooks.put("removeGnssNavigationMessageListener", new SwallowWhenFakeHook(
                    "removeGnssNavigationMessageListener", -1));

            // sendExtraCommand's third param is an inout Bundle; decoding it as IN misaligns.
            final Map<String, int[]> outParams = new HashMap<>();
            outParams.put("sendExtraCommand", new int[]{
                    AidlParcelCodec.DIR_IN,
                    AidlParcelCodec.DIR_IN,
                    AidlParcelCodec.DIR_INOUT,
            });

            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, hooks, outParams));
        } catch (Throwable t) {
            // Registration must not break HookManager.init().
            Log.e(TAG, "unable to register location hooks", t);
        }
    }

    // packageIndex < 0 means the method has no callingPackage parameter.
    private static void rewriteCallingPackage(Object[] args, int packageIndex) {
        if (args == null || packageIndex < 0 || packageIndex >= args.length) {
            return;
        }
        if (!(args[packageIndex] instanceof String)) {
            return;
        }
        final String host = ClientCore.getInstance().getHostPackageName();
        if (host == null || host.equals(args[packageIndex])) {
            return;
        }
        args[packageIndex] = host;
    }

    // Recompute LocationRequest app-ops / WorkSource flags for a local-uid call.
    private static void fixLocationRequests(Object[] args) {
        if (args == null || LocationRequestL.TYPE == null) {
            return;
        }
        for (Object arg : args) {
            if (arg != null && LocationRequestL.TYPE.isInstance(arg)) {
                if (LocationRequestL.mHideFromAppOps != null) {
                    LocationRequestL.mHideFromAppOps.set(arg, false);
                }
                if (LocationRequestL.mWorkSource != null) {
                    LocationRequestL.mWorkSource.set(arg, null);
                }
            }
        }
    }

    private static Object findListener(Object[] args) {
        if (args == null) {
            return null;
        }
        for (Object arg : args) {
            if (arg instanceof android.os.IInterface) {
                return arg;
            }
        }
        return null;
    }

    private static boolean trySetBoolean(Object target, String field, boolean value) {
        try {
            final Field f = target.getClass().getDeclaredField(field);
            f.setAccessible(true);
            f.set(target, value);
            return true;
        } catch (Throwable ignored) {
            // Field name varies by version; caller tries the next name.
            return false;
        }
    }

    static Location createFakeLocation() {
        final DeviceConfig config = DeviceConfig.get();
        final Location location = new Location(LocationManager.GPS_PROVIDER);
        location.setLatitude(config.latitude);
        location.setLongitude(config.longitude);
        location.setAccuracy(3f);
        location.setTime(System.currentTimeMillis());
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
            location.setElapsedRealtimeNanos(SystemClock.elapsedRealtimeNanos());
        }
        return location;
    }

    enum ListenerKind {
        STATUS, NMEA
    }

    static final class ListenerHook extends BinderMethodHook {

        private final String methodName;
        private final int packageIndex;
        private final ListenerKind kind;
        private final boolean add;

        ListenerHook(String methodName, int packageIndex, ListenerKind kind, boolean add) {
            this.methodName = methodName;
            this.packageIndex = packageIndex;
            this.kind = kind;
            this.add = add;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final Object listener = findListener(args);
            if (DeviceConfig.get().hasFakeLocation()) {
                if (add) {
                    if (kind == ListenerKind.STATUS) {
                        FakeLocationDispatcher.get().addStatus(listener);
                    } else {
                        FakeLocationDispatcher.get().addNmea(listener);
                    }
                } else {
                    if (kind == ListenerKind.STATUS) {
                        FakeLocationDispatcher.get().removeStatus(listener);
                    } else {
                        FakeLocationDispatcher.get().removeNmea(listener);
                    }
                }
                return null;
            }
            rewriteCallingPackage(args, packageIndex);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class LocationUpdatesHook extends BinderMethodHook {

        private final String methodName;
        private final int packageIndex;
        private final boolean add;

        LocationUpdatesHook(String methodName, int packageIndex, boolean add) {
            this.methodName = methodName;
            this.packageIndex = packageIndex;
            this.add = add;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            final Object listener = findListener(args);
            if (DeviceConfig.get().hasFakeLocation()) {
                if (add) {
                    FakeLocationDispatcher.get().add(listener);
                } else {
                    FakeLocationDispatcher.get().remove(listener);
                }
                return null;
            }
            fixLocationRequests(args);
            rewriteCallingPackage(args, packageIndex);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // Swallow locally while fake location is on; otherwise rewrite pkg and ask the real service.
    static final class SwallowWhenFakeHook extends BinderMethodHook {

        private final String methodName;
        private final int packageIndex;

        SwallowWhenFakeHook(String methodName, int packageIndex) {
            this.methodName = methodName;
            this.packageIndex = packageIndex;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return null;
            }
            fixLocationRequests(args);
            rewriteCallingPackage(args, packageIndex);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // getLastLocation(provider, request, packageName, attributionTag): packageName at index 2.
    static final class GetLastLocationHook extends BinderMethodHook {
        private static final String METHOD = "getLastLocation";
        private static final int PACKAGE_INDEX = 2;

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return createFakeLocation();
            }
            rewriteCallingPackage(args, PACKAGE_INDEX);
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class GetAllProvidersHook extends BinderMethodHook {
        private static final String METHOD = "getAllProviders";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return Arrays.asList(LocationManager.GPS_PROVIDER, LocationManager.NETWORK_PROVIDER);
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class GetBestProviderHook extends BinderMethodHook {
        private static final String METHOD = "getBestProvider";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return LocationManager.GPS_PROVIDER;
            }
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class ProviderEnabledHook extends BinderMethodHook {

        private final String methodName;

        ProviderEnabledHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return Boolean.TRUE;
            }
            MethodParameterUtils.replaceLastUserId(args);
            final Object result = NativeCalls.callQuietly(SERVICE, methodName, args);
            // On failure return false; never re-forward the un-normalized userId.
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    static final class LocationEnabledHook extends BinderMethodHook {
        private static final String METHOD = "isLocationEnabledForUser";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return Boolean.TRUE;
            }
            MethodParameterUtils.replaceLastUserId(args);
            final Object result = NativeCalls.callQuietly(SERVICE, METHOD, args);
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // Clear network/cell requirement bits so fake location still reaches apps.
    // Field names: Android 16 mHasNetworkRequirement/mHasCellRequirement; older mRequiresNetwork/mRequiresCell.
    static final class ProviderPropertiesHook extends BinderMethodHook {
        private static final String METHOD = "getProviderProperties";

        @Override
        protected Object beforeHook(Object[] args) {
            final Object result = NativeCalls.callQuietly(SERVICE, METHOD, args);
            if (result != null && DeviceConfig.get().hasFakeLocation()) {
                if (trySetBoolean(result, "mHasNetworkRequirement", false)) {
                    trySetBoolean(result, "mHasCellRequirement", false);
                } else {
                    trySetBoolean(result, "mRequiresNetwork", false);
                    trySetBoolean(result, "mRequiresCell", false);
                }
            }
            return result;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // Fake location always answers true ("command accepted"), apps gate further requests on it.
    static final class SendExtraCommandHook extends BinderMethodHook {
        private static final String METHOD = "sendExtraCommand";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return Boolean.TRUE;
            }
            final Object result = NativeCalls.callQuietly(SERVICE, METHOD, args);
            // inout extras were decoded and re-encoded; do not fall back to raw forwarding.
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
