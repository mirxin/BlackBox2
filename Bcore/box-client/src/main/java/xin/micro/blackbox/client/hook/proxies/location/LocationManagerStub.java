package xin.micro.blackbox.client.hook.proxies.location;

import android.content.Context;
import android.location.Location;
import android.location.LocationManager;
import android.os.Build;
import android.os.SystemClock;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.util.Arrays;

import mirror.android.location.ILocationManager;
import mirror.android.location.LocationRequestL;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceLastUserIdMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Location service ({@code ILocationManager}).
 *
 * <p>Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.location.LocationManagerStub}
 * / {@code MethodProxies}: WorkSource/app-ops cleanup, user-id rewrites, and — when
 * {@link DeviceConfig#hasFakeLocation()} — a fake {@code Location} for
 * {@code getLastLocation}/{@code getLastKnownLocation}, fake provider answers, and a no-op GPS
 * status callback. The fake location is opt-in; when disabled the original behaviour is unchanged.</p>
 *
 * <p>VirtualBox's per-app virtual-location server (mock providers, GPS listener threads, fake cell
 * info) is not ported; this is the minimal config-backed equivalent.</p>
 */
public class LocationManagerStub extends BinderInvocationStub {

    public LocationManagerStub() {
        super(ServiceManager.getService.call(Context.LOCATION_SERVICE));
    }

    @Override
    protected Object getWho() {
        return ILocationManager.Stub.asInterface.call(ServiceManager.getService.call(Context.LOCATION_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.LOCATION_SERVICE);
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new GnssStatusMethodHook("registerGnssStatusCallback", true));
        addMethodHook(new GnssStatusMethodHook("addGpsStatusListener", true));
        addMethodHook(new GnssStatusMethodHook("unregisterGnssStatusCallback", false));
        addMethodHook(new GnssStatusMethodHook("removeGpsStatusListener", false));
        addMethodHook(new NmeaMethodHook("addNmeaListener", true));
        addMethodHook(new NmeaMethodHook("removeNmeaListener", false));
        // Ported from VirtualBox MethodProxies.fixLocationRequest.
        addMethodHook(new FixLocationRequestMethodHook("requestLocationUpdates"));
        addMethodHook(new FixLocationRequestMethodHook("requestLocationUpdatesPI"));
        addMethodHook(new RemoveUpdatesMethodHook("removeUpdates"));
        addMethodHook(new RemoveUpdatesMethodHook("removeUpdatesPI"));
        addMethodHook(new GetFakeLocationMethodHook("getLastLocation"));
        addMethodHook(new GetFakeLocationMethodHook("getLastKnownLocation"));
        // Ported from VirtualBox MethodProxies (fake-location provider answers).
        addMethodHook(new StaticMethodHook("getAllProviders") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeLocation()) {
                    return Arrays.asList(LocationManager.GPS_PROVIDER, LocationManager.NETWORK_PROVIDER);
                }
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new StaticMethodHook("getBestProvider") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeLocation()) {
                    return LocationManager.GPS_PROVIDER;
                }
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new StaticMethodHook("isProviderEnabled") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeLocation()) {
                    return true;
                }
                return super.hook(who, method, args);
            }
        });
        // Ported from VirtualBox MethodProxies FakeReplaceLastPkgMethodProxy entries.
        addMethodHook(new FakeOrForwardMethodHook("addProximityAlert", 0));
        addMethodHook(new FakeOrForwardMethodHook("requestGeofence", 0));
        addMethodHook(new FakeOrForwardMethodHook("removeGeofence", 0));
        // addNmeaListener / removeNmeaListener 已经由上面的 NmeaMethodHook 接管：
        // 它既负责把监听器登记进 FakeLocationDispatcher（伪造定位时才有意义），
        // 也负责非伪造时把包名换成宿主。这里<b>不能</b>再用 FakeOrForwardMethodHook 注册
        // 同名项 —— ClassInvocationStub.addMethodHook 是 Map.put，后注册的会静默覆盖先
        // 注册的，结果就是 FakeLocationDispatcher 永远收不到 addNmea，伪造 NMEA 语句
        // 一条都发不出去（而 hook 看起来「注册成功了」）。
        addMethodHook(new FakeOrForwardMethodHook("addGpsMeasurementListener", true));
        addMethodHook(new FakeOrForwardMethodHook("addGpsNavigationMessageListener", true));
        addMethodHook(new FakeOrForwardMethodHook("removeGpsMeasurementListener", 0));
        addMethodHook(new FakeOrForwardMethodHook("removeGpsNavigationMessageListener", 0));
        addMethodHook(new StaticMethodHook("sendExtraCommand") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeLocation()) {
                    return true;
                }
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new MethodHook() {
            @Override
            protected String getMethodName() {
                return "getProviderProperties";
            }

            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                Object result = method.invoke(who, args);
                if (DeviceConfig.get().hasFakeLocation() && result != null) {
                    trySetBoolean(result, "mRequiresNetwork", false);
                    trySetBoolean(result, "mRequiresCell", false);
                }
                return result;
            }
        });
        // Ported from VirtualBox LocationManagerStub (the parts that do not need a
        // virtual-location / mock-provider subsystem).
        addMethodHook(new ReplaceLastUserIdMethodHook("isProviderEnabledForUser"));
        addMethodHook(new ReplaceLastUserIdMethodHook("isLocationEnabledForUser"));
        if (BuildCompat.isQ()) {
            addMethodHook(new StaticMethodHook("setLocationControllerExtraPackageEnabled") {
                @Override
                protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                    return null;
                }
            });
            addMethodHook(new StaticMethodHook("setExtraLocationControllerPackageEnabled") {
                @Override
                protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                    return null;
                }
            });
        }
    }

    @Override
    public Object invoke(Object proxy, Method method, Object[] args) throws Throwable {
        MethodParameterUtils.replaceLastAppPkg(args);
        return super.invoke(proxy, method, args);
    }

    /** Ported from VirtualBox {@code MethodProxies.AddGpsStatusListener}/{@code RemoveGpsStatusListener}. */
    static class GnssStatusMethodHook extends MethodHook {
        private final String mName;
        private final boolean mAdd;

        GnssStatusMethodHook(String name, boolean add) {
            this.mName = name;
            this.mAdd = add;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (DeviceConfig.get().hasFakeLocation()) {
                if (mAdd) {
                    FakeLocationDispatcher.get().addStatus(findListenerTransport(args));
                } else {
                    FakeLocationDispatcher.get().removeStatus(findListenerTransport(args));
                }
                return mAdd ? Boolean.TRUE : 0;
            }
            MethodParameterUtils.replaceLastAppPkg(args);
            return method.invoke(who, args);
        }
    }

    /** Ported from VirtualBox NMEA listener handling. */
    static class NmeaMethodHook extends MethodHook {
        private final String mName;
        private final boolean mAdd;

        NmeaMethodHook(String name, boolean add) {
            this.mName = name;
            this.mAdd = add;
        }

        @Override
        protected String getMethodName() {
            return mName;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (DeviceConfig.get().hasFakeLocation()) {
                if (mAdd) {
                    FakeLocationDispatcher.get().addNmea(findListenerTransport(args));
                } else {
                    FakeLocationDispatcher.get().removeNmea(findListenerTransport(args));
                }
                return 0;
            }
            MethodParameterUtils.replaceLastAppPkg(args);
            return method.invoke(who, args);
        }
    }

    /**
     * Ported from VirtualBox {@code location.MethodProxies.fixLocationRequest}. Uses the mirror
     * {@code TYPE} instead of referencing {@code android.location.LocationRequest} directly, so it
     * stays safe on pre-Android-12 devices where that public class does not exist.
     */
    static class FixLocationRequestMethodHook extends StaticMethodHook {

        FixLocationRequestMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            fixLocationRequests(args);
            if (DeviceConfig.get().hasFakeLocation()) {
                // Do NOT register with the real service (that would leak the genuine location);
                // instead deliver the configured fake location to the listener ourselves.
                FakeLocationDispatcher.get().add(findListenerTransport(args));
                return 0;
            }
            return super.hook(who, method, args);
        }
    }

    /** Ported from VirtualBox {@code MethodProxies.GetLastLocation}/{@code GetLastKnownLocation}. */
    static class GetFakeLocationMethodHook extends StaticMethodHook {

        GetFakeLocationMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            fixLocationRequests(args);
            if (DeviceConfig.get().hasFakeLocation()) {
                return createFakeLocation();
            }
            return super.hook(who, method, args);
        }
    }

    private static void fixLocationRequests(Object[] args) {
        if (args != null && LocationRequestL.TYPE != null) {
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
    }

    static Location createFakeLocation() {
        DeviceConfig config = DeviceConfig.get();
        Location location = new Location(LocationManager.GPS_PROVIDER);
        location.setLatitude(config.latitude);
        location.setLongitude(config.longitude);
        location.setAccuracy(3f);
        location.setTime(System.currentTimeMillis());
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.JELLY_BEAN_MR1) {
            location.setElapsedRealtimeNanos(SystemClock.elapsedRealtimeNanos());
        }
        return location;
    }

    /** Ported from VirtualBox {@code FakeReplaceLastPkgMethodProxy}. */
    static class FakeOrForwardMethodHook extends StaticMethodHook {
        private final Object mDefault;

        FakeOrForwardMethodHook(String name, Object defaultValue) {
            super(name);
            this.mDefault = defaultValue;
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (DeviceConfig.get().hasFakeLocation()) {
                return mDefault;
            }
            MethodParameterUtils.replaceLastAppPkg(args);
            return super.hook(who, method, args);
        }
    }

    private static void trySetBoolean(Object target, String field, boolean value) {
        try {
            Field f = target.getClass().getDeclaredField(field);
            f.setAccessible(true);
            f.set(target, value);
        } catch (Throwable ignored) {
            // ProviderProperties layout differs across versions; best effort.
        }
    }

    /** Ported from VirtualBox {@code MethodProxies.RemoveUpdates}. */
    static class RemoveUpdatesMethodHook extends StaticMethodHook {
        RemoveUpdatesMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (DeviceConfig.get().hasFakeLocation()) {
                FakeLocationDispatcher.get().remove(findListenerTransport(args));
                return 0;
            }
            return super.hook(who, method, args);
        }
    }

    /** Finds the {@code LocationManager$ListenerTransport} (IInterface) among the arguments. */
    static Object findListenerTransport(Object[] args) {
        if (args == null) {
            return null;
        }
        if (mirror.android.location.LocationManager.ListenerTransport.TYPE != null) {
            for (Object arg : args) {
                if (arg != null
                        && mirror.android.location.LocationManager.ListenerTransport.TYPE.isInstance(arg)) {
                    return arg;
                }
            }
        }
        for (Object arg : args) {
            if (arg instanceof android.os.IInterface) {
                return arg;
            }
        }
        return null;
    }
}
