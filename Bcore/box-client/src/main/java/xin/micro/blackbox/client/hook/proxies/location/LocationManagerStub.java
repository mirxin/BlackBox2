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
 * 位置服务（{@code ILocationManager}），走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.location.LocationManagerStub}
 * / {@code MethodProxies}。原实现是 {@code BinderInvocationStub}，并且在 {@code invoke()} 里对
 * <b>整个接口</b>统一做 {@code replaceLastAppPkg}。迁移后注入链消失（不再改
 * {@code ServiceManager.sCache}），并且按契约 §6.2 <b>逐方法</b>登记改写 hook ——
 * native 拦截没有「全接口默认 hook」，未认领的事务转发的是调用方原始 Parcel，
 * 改 {@code args} 副本不会生效，所以每条 hook 都要「带改写后的参数自己问一次真实服务」。</p>
 *
 * <h3>相对旧实现删掉 / 改名的 hook（AOSP 16 AIDL 为准）</h3>
 *
 * <p>旧 hook 的方法名逐个对照
 * {@code frameworks/base/location/java/android/location/ILocationManager.aidl}：</p>
 *
 * <ul>
 *   <li>{@code addGpsStatusListener} / {@code removeGpsStatusListener} →
 *       {@code registerGnssStatusCallback} / {@code unregisterGnssStatusCallback}。</li>
 *   <li>{@code addNmeaListener} / {@code removeNmeaListener} →
 *       {@code registerGnssNmeaCallback} / {@code unregisterGnssNmeaCallback}。</li>
 *   <li>{@code requestLocationUpdates} / {@code removeUpdates} →
 *       {@code registerLocationListener} / {@code unregisterLocationListener}；
 *       {@code requestLocationUpdatesPI} / {@code removeUpdatesPI} →
 *       {@code registerLocationPendingIntent} / {@code unregisterLocationPendingIntent}。</li>
 *   <li>{@code getLastKnownLocation} 已被并入 {@code getLastLocation(provider,
 *       LastLocationRequest, packageName, attributionTag)} —— 16 里没有独立的
 *       「last known」事务。</li>
 *   <li>{@code addGpsMeasurementListener} / {@code removeGpsMeasurementListener} →
 *       {@code addGnssMeasurementsListener} / {@code removeGnssMeasurementsListener}；
 *       {@code addGpsNavigationMessageListener} / {@code removeGpsNavigationMessageListener} →
 *       {@code addGnssNavigationMessageListener} / {@code removeGnssNavigationMessageListener}。</li>
 *   <li>{@code addProximityAlert} —— <b>删除</b>。接近警报在 Android 11 就从
 *       {@code ILocationManager} 移除（由 {@code LocationManagerService} 拆到 geofence 子系统），
 *       16 的 AIDL 里没有任何等价事务，不伪造。</li>
 *   <li>{@code setLocationControllerExtraPackageEnabled} —— <b>删除</b>。16 只剩
 *       {@code setExtraLocationControllerPackageEnabled(boolean)}（旧代码里另外那一条就是它，
 *       已保留）。</li>
 *   <li>{@code isProviderEnabled} → {@code isProviderEnabledForUser(provider, userId)}。</li>
 *   <li>{@code requestGeofence} / {@code removeGeofence} 在 16 仍存在，保持。</li>
 * </ul>
 *
 * <h3>callingPackage 改写：为什么按「下标」而不是 replaceLastAppPkg</h3>
 *
 * <p>旧代码用 {@link MethodParameterUtils#replaceLastAppPkg(Object[])}（改<b>最后一个</b>
 * {@code String}）。16 的签名普遍是
 * {@code (…, String packageName, String attributionTag, String listenerId)}，
 * 最后一个 String 已经是 {@code listenerId}，照搬会把 listener id 改坏、而真正的
 * callingPackage 漏改。这里按 AIDL 声明逐方法给出 packageName 的下标，直接把它换成宿主包名 ——
 * 在访客进程里「调用者包名」就是访客自己，无条件替换成宿主包名是唯一正确语义，
 * 也不需要靠「值是否等于访客包名」来猜。</p>
 *
 * <h3>已知遗留（不在本批迁移契约内）</h3>
 *
 * <p>伪造定位的<b>周期投递</b>仍走 {@link FakeLocationDispatcher}，而它的投递实现依赖
 * {@code mirror.android.location.LocationManager$ListenerTransport}。Android 16 里对应的内部类
 * 已改名（{@code LocationListenerTransport} / {@code GnssStatusTransport} /
 * {@code GnssNmeaTransport}），mirror 解析为 null，因此「伪造开启时监听器收不到回调」是
 * 既有缺陷、不是本次迁移引入的。单个查询（{@code getLastLocation}）不受影响。</p>
 */
public final class LocationManagerStub {
    private static final String TAG = "LocationManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 ILocationManager.aidl。
     */
    private static final String DESCRIPTOR = "android.location.ILocationManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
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
            // --- GNSS 状态 / NMEA 监听：伪造时本地吞掉，否则改写 callingPackage 后转发 ---
            hooks.put("registerGnssStatusCallback", new ListenerHook(
                    "registerGnssStatusCallback", 1, ListenerKind.STATUS, true));
            hooks.put("unregisterGnssStatusCallback", new ListenerHook(
                    "unregisterGnssStatusCallback", -1, ListenerKind.STATUS, false));
            hooks.put("registerGnssNmeaCallback", new ListenerHook(
                    "registerGnssNmeaCallback", 1, ListenerKind.NMEA, true));
            hooks.put("unregisterGnssNmeaCallback", new ListenerHook(
                    "unregisterGnssNmeaCallback", -1, ListenerKind.NMEA, false));

            // --- 位置更新：伪造时不向真实服务注册（那会漏真实位置），改为本地投递 ---
            hooks.put("registerLocationListener", new LocationUpdatesHook(
                    "registerLocationListener", 3, true));
            hooks.put("unregisterLocationListener", new LocationUpdatesHook(
                    "unregisterLocationListener", -1, false));
            hooks.put("registerLocationPendingIntent", new SwallowWhenFakeHook(
                    "registerLocationPendingIntent", 3));
            hooks.put("unregisterLocationPendingIntent", new SwallowWhenFakeHook(
                    "unregisterLocationPendingIntent", -1));

            // --- 单次 / 缓存查询 ---
            hooks.put("getLastLocation", new GetLastLocationHook());

            // --- 提供者枚举与能力 ---
            hooks.put("getAllProviders", new GetAllProvidersHook());
            hooks.put("getBestProvider", new GetBestProviderHook());
            hooks.put("isProviderEnabledForUser", new ProviderEnabledHook("isProviderEnabledForUser"));
            hooks.put("isLocationEnabledForUser", new LocationEnabledHook());
            hooks.put("getProviderProperties", new ProviderPropertiesHook());

            // --- 围栏 / 额外命令 / 测试用扩展包开关 ---
            hooks.put("requestGeofence", new SwallowWhenFakeHook("requestGeofence", 2));
            hooks.put("removeGeofence", new SwallowWhenFakeHook("removeGeofence", -1));
            hooks.put("sendExtraCommand", new SendExtraCommandHook());
            hooks.put("setExtraLocationControllerPackageEnabled",
                    new SwallowWhenFakeHook("setExtraLocationControllerPackageEnabled", -1));

            // --- GNSS 测量 / 导航电文监听 ---
            hooks.put("addGnssMeasurementsListener", new SwallowWhenFakeHook(
                    "addGnssMeasurementsListener", 2));
            hooks.put("removeGnssMeasurementsListener", new SwallowWhenFakeHook(
                    "removeGnssMeasurementsListener", -1));
            hooks.put("addGnssNavigationMessageListener", new SwallowWhenFakeHook(
                    "addGnssNavigationMessageListener", 1));
            hooks.put("removeGnssNavigationMessageListener", new SwallowWhenFakeHook(
                    "removeGnssNavigationMessageListener", -1));

            // sendExtraCommand 的第三个参数是 inout Bundle：AIDL 里它不在 data 里，
            // 按「全部 in」解码必然错位、整条 hook 静默失效（契约 §6.3）。
            final Map<String, int[]> outParams = new HashMap<>();
            outParams.put("sendExtraCommand", new int[]{
                    AidlParcelCodec.DIR_IN,
                    AidlParcelCodec.DIR_IN,
                    AidlParcelCodec.DIR_INOUT,
            });

            NativeBinderRegistry.register(new NativeBinderRegistry.Interface(
                    DESCRIPTOR, interfaceClass, hooks, outParams));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register location hooks", t);
        }
    }

    // ---------------------------------------------------------------- hooks

    /**
     * 把 AIDL 声明为 {@code packageName} 的那个参数换成宿主包名。
     *
     * <p>{@code packageIndex < 0} 表示该方法没有 callingPackage 参数。</p>
     */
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

    /**
     * 把参数里 {@code LocationRequest} 的 app-ops / WorkSource 标记按「本地调用」重算。
     */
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

    /**
     * 参数里的监听器（{@code IInterface}）：AIDL 的 listener 参数都是 binder。
     */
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
            // 字段名逐版本不同，调用方会再试另一组名字。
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

    /**
     * GNSS 状态 / NMEA 监听的登记与注销。
     */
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
                // 不向真实服务注册（否则会漏真实定位），本地吞掉。
                return null;
            }
            rewriteCallingPackage(args, packageIndex);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        /**
         * 四条都是 void：真实调用返回 null 时也要算「已处理」（契约 §6.1）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * 位置更新登记 / 注销（{@code ILocationListener}）。
     */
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
                // 刻意不向真实服务注册：那会把真实位置持续回灌给访客。
                if (add) {
                    FakeLocationDispatcher.get().add(listener);
                } else {
                    FakeLocationDispatcher.get().remove(listener);
                }
                return null;
            }
            // LocationRequest 里的 WorkSource / app-ops 标记按调用方 uid 重算。
            fixLocationRequests(args);
            rewriteCallingPackage(args, packageIndex);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * 伪造开启时本地吞掉、否则改写 callingPackage 后转发。
     *
     * <p>用于 {@code PendingIntent} 版本的位置更新、围栏、GNSS 测量/导航电文监听，以及
     * 16 上「测试用扩展位置控制器」这类纯 void 入口 —— 它们的伪造影晌都是「不要真的注册」。</p>
     */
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

    /**
     * {@code getLastLocation(String provider, LastLocationRequest request, String packageName,
     * String attributionTag)}。
     *
     * <p>伪造时直接给合成 {@link Location}；否则改写 packageName（下标 2）后问真实服务。
     * {@code LastLocationRequest} 的 app-ops 标记在伪造路径上无需处理 —— 我们根本不去问系统。</p>
     */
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

        /**
         * 真实服务在没有缓存定位时回答 null，而参数改写必须生效 —— 不声明这一条会被
         * 判成「不认领」并退回带访客包名的原始转发（契约 §6.1 反向条款）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code getAllProviders()}：伪造时只暴露 GPS + NETWORK 两个提供者。
     */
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

    // ---------------------------------------------------------------- 辅助

    /**
     * {@code getBestProvider(Criteria, boolean)}：伪造时恒 GPS。
     */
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

    /**
     * {@code isProviderEnabledForUser(String provider, int userId)}。
     *
     * <p>伪造时恒 {@code true}（否则访客看到的「定位服务已关闭」会让它直接不进定位流程）；
     * 否则把末尾的 userId/uid 归一后问真实服务。</p>
     */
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
            // 真实调用失败（callQuietly 给 null）时不能退回转发 —— 那会带着未归一的 userId
            // 再来一次，等于改写白做。boolean 声明下 null 会写成 false（「未启用」），
            // 与「查不到」同义，比抛 SecurityException 安全。
            return result != null ? result : Boolean.FALSE;
        }

        /**
         * 声明返回 boolean，恒截断（理由见 beforeHook）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code isLocationEnabledForUser(int userId)}。
     */
    static final class LocationEnabledHook extends BinderMethodHook {
        private static final String METHOD = "isLocationEnabledForUser";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return Boolean.TRUE;
            }
            MethodParameterUtils.replaceLastUserId(args);
            final Object result = NativeCalls.callQuietly(SERVICE, METHOD, args);
            // 同上：真实调用失败时给 false 截断，不退回到「带未归一 userId」的转发。
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code getProviderProperties(String provider)}。
     *
     * <p>伪造时把「需要网络 / 需要基站」两个能力位抹成 false：某些 ROM 的
     * {@code LocationManager} 在 provider 声明需要网络而当前网络状态不匹配时会直接不派发请求，
     * 伪造定位就永远等不到回调。</p>
     *
     * <p>字段名逐版本改过：Android 16 是 {@code mHasNetworkRequirement} /
     * {@code mHasCellRequirement}，老版本是 {@code mRequiresNetwork} / {@code mRequiresCell}，
     * 两个名字都试。</p>
     */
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

    /**
     * {@code sendExtraCommand(String provider, String command, inout Bundle extras)}。
     *
     * <p>{@code extras} 是 <b>inout</b>：它在 data 里（要读），并且要在 reply 里写回。
     * 方向表在 {@link #register()} 里按 AIDL 声明逐位登记，缺了它解码必然错位、整条 hook
     * 静默失效（契约 §6.3）。</p>
     *
     * <p>伪造时恒 {@code true}：这是 {@code LocationManager.sendExtraCommand} 的
     * 「命令已下发」语义，应用据此决定要不要继续请求定位；给 false 会让它在伪造场景下放弃。</p>
     */
    static final class SendExtraCommandHook extends BinderMethodHook {
        private static final String METHOD = "sendExtraCommand";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeLocation()) {
                return Boolean.TRUE;
            }
            final Object result = NativeCalls.callQuietly(SERVICE, METHOD, args);
            // 真实调用失败时给 false 截断：inout 的 extras 已经在本地被解码/重编码过一次，
            // 退回原始转发既不干净也不安全。
            return result != null ? result : Boolean.FALSE;
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }
}
