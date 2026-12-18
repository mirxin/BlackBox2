package xin.micro.blackbox.client.hook.proxies.wifi;

import android.content.Context;
import android.net.DhcpInfo;
import android.net.wifi.ScanResult;
import android.net.wifi.SupplicantState;
import android.net.wifi.WifiConfiguration;
import android.net.wifi.WifiInfo;
import android.net.wifi.WifiManager;
import android.os.WorkSource;
import android.util.Log;

import java.net.InetAddress;
import java.net.NetworkInterface;
import java.net.SocketException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Random;
import java.util.UUID;
import java.util.regex.Pattern;

import mirror.android.net.wifi.WifiSsid;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.NativeBinderRegistry;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * Wi-Fi 服务（{@code IWifiManager}），走 native binder 拦截。
 *
 * <p>Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.wifi.WifiManagerStub}。
 * 原实现是 {@code BinderInvocationStub}：把 {@code java.lang.reflect.Proxy} 塞进
 * {@code ServiceManager.sCache}，并额外改 {@code WifiManager.mService} / {@code sService}
 * 两个单例字段。迁移后注入链整段消失（契约 §8.6 —— 不再写系统单例字段），事务在
 * {@code IPCThreadState::transact} 上被拦下后就地处理。</p>
 *
 * <h3>语义（与旧实现逐条对应）</h3>
 *
 * <ul>
 *   <li><b>callingPackage 还原</b>：访客传自己的包名、uid 却是宿主的，
 *       {@code WifiServiceImpl} 的 {@code checkPackage} / app-ops 校验会抛
 *       {@code SecurityException}。改写后<b>自己问一次真实服务</b>（native 拦截不能「改参数放行」，契约 §1）。</li>
 *   <li><b>WorkSource 去除</b>：锁 / 扫描类接口带 {@code WorkSource} 时，服务端会按
 *       workSource 里的 uid 做额外校验，而那是访客的虚拟 uid。置 null 后按调用方 uid 处理。</li>
 *   <li><b>伪造 Wi-Fi</b>：仅当 {@link DeviceConfig#hasFakeWifi()} 时返回合成数据；
 *       否则返回真实值（但 MAC / BSSID 一律抹成不可路由地址，与
 *       {@code TelephonyManagerStub} / {@code BluetoothStub} 的标识符策略一致）。</li>
 * </ul>
 *
 * <h3>相对旧实现删掉 / 改名的 hook（AOSP 16 AIDL 为准）</h3>
 *
 * <p>旧 hook 的方法名逐个对照
 * {@code packages/modules/Wifi/framework/java/android/net/wifi/IWifiManager.aidl}：</p>
 *
 * <ul>
 *   <li>{@code isWifiEnabled} — <b>删除</b>。它从来不是 AIDL 方法：
 *       {@code WifiManager.isWifiEnabled()} 是 {@code getWifiState() == WIFI_STATE_ENABLED}
 *       的 Java 便捷方法，最终落到 AIDL 的 {@code getWifiEnabledState()}。旧 hook 在旧版本上
 *       也一直没匹配上；伪造语义由 {@code getWifiEnabledState} 那一条承担。</li>
 *   <li>{@code createDhcpInfo} — <b>删除并并入 {@code getDhcpInfo}</b>。AOSP 16 的 AIDL 只有
 *       {@code DhcpInfo getDhcpInfo(String packageName)}；旧名字是更早版本内部方法的残留。</li>
 *   <li>{@code getBatchedScanResults} / {@code requestBatchedScan} /
 *       {@code startLocationRestrictedScan} — <b>全部删除</b>。批量扫描（batched scan）在
 *       Android 8 就被移除，16 的 AIDL 里已无任何对应方法，没有可迁移的等价物。</li>
 *   <li>{@code setWifiApConfiguration} 的返回类型在 16 是 {@code boolean}（旧代码给的是
 *       {@code int 0}），这里给 {@code Boolean.FALSE} 保持一致语义（「未设置成功」）。</li>
 * </ul>
 *
 * <p>旧代码里 {@code Build.VERSION.SDK_INT >= KITKAT/LOLLIPOP} 的分支已删：本模块
 * {@code minSdkVersion} 是 23（Android 6），那两个分支恒为真，留着只是噪音。</p>
 */
public final class WifiManagerStub {
    private static final String TAG = "WifiManagerStub";

    /**
     * AIDL 的 {@code DESCRIPTOR}，逐字抄自 IWifiManager.aidl。
     */
    private static final String DESCRIPTOR = "android.net.wifi.IWifiManager";

    /**
     * {@code ServiceManager} 里的名字。
     */
    private static final String SERVICE = Context.WIFI_SERVICE;

    private WifiManagerStub() {
    }

    public static void register() {
        final Class<?> interfaceClass = NativeCalls.interfaceOf(DESCRIPTOR);
        if (interfaceClass == null) {
            Log.w(TAG, DESCRIPTOR + " unavailable; wifi hooks stay un-installed");
            return;
        }
        try {
            final Map<String, BinderMethodHook> hooks = new HashMap<>();
            hooks.put("getWifiEnabledState", new FakeWifiStateHook());
            hooks.put("getDhcpInfo", new GetDhcpInfoHook());
            hooks.put("getConnectionInfo", new GetConnectionInfoHook());
            hooks.put("getScanResults", new GetScanResultsHook());
            hooks.put("acquireWifiLock", new RemoveWorkSourceHook("acquireWifiLock", true));
            hooks.put("updateWifiLockWorkSource",
                    new RemoveWorkSourceHook("updateWifiLockWorkSource", false));
            hooks.put("setWifiEnabled", new ReplaceCallingPkgHook("setWifiEnabled"));
            hooks.put("startScan", new RemoveWorkSourceHook("startScan", true));
            hooks.put("getWifiApConfiguration", new GetWifiApConfigurationHook());
            hooks.put("setWifiApConfiguration", new FakeApConfigHook());
            hooks.put("startLocalOnlyHotspot", new ReplaceCallingPkgHook("startLocalOnlyHotspot"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // 注册期异常在 HookManager.init() 的早期路径上，抛出去会打断后面所有服务。
            Log.e(TAG, "unable to register wifi hooks", t);
        }
    }

    // ---------------------------------------------------------------- hooks

    private static WifiInfo createWifiInfo() {
        if (mirror.android.net.wifi.WifiInfo.ctor == null) {
            return null;
        }
        final DeviceConfig config = DeviceConfig.get();
        final WifiInfo info = mirror.android.net.wifi.WifiInfo.ctor.newInstance();
        final IPInfo ip = getIPInfo();
        final InetAddress address = ip != null ? ip.addr : null;
        if (mirror.android.net.wifi.WifiInfo.mNetworkId != null) {
            mirror.android.net.wifi.WifiInfo.mNetworkId.set(info, 1);
        }
        if (mirror.android.net.wifi.WifiInfo.mSupplicantState != null) {
            mirror.android.net.wifi.WifiInfo.mSupplicantState.set(info, SupplicantState.COMPLETED);
        }
        if (mirror.android.net.wifi.WifiInfo.mBSSID != null) {
            mirror.android.net.wifi.WifiInfo.mBSSID.set(info, config.wifiBssidOrDefault());
        }
        if (mirror.android.net.wifi.WifiInfo.mMacAddress != null) {
            mirror.android.net.wifi.WifiInfo.mMacAddress.set(
                    info, config.wifiMacOr(DeviceConfig.DEFAULT_MAC));
        }
        if (mirror.android.net.wifi.WifiInfo.mIpAddress != null) {
            mirror.android.net.wifi.WifiInfo.mIpAddress.set(info, address);
        }
        if (mirror.android.net.wifi.WifiInfo.mLinkSpeed != null) {
            mirror.android.net.wifi.WifiInfo.mLinkSpeed.set(info, 65);
        }
        if (mirror.android.net.wifi.WifiInfo.mFrequency != null) {
            mirror.android.net.wifi.WifiInfo.mFrequency.set(info, 5000);
        }
        if (mirror.android.net.wifi.WifiInfo.mRssi != null) {
            mirror.android.net.wifi.WifiInfo.mRssi.set(info, 200);
        }
        final String ssid = config.wifiSsidOr("AndroidAP");
        if (mirror.android.net.wifi.WifiInfo.mWifiSsid != null
                && WifiSsid.createFromAsciiEncoded != null) {
            mirror.android.net.wifi.WifiInfo.mWifiSsid.set(
                    info, WifiSsid.createFromAsciiEncoded.call(ssid));
        } else if (mirror.android.net.wifi.WifiInfo.mSSID != null) {
            mirror.android.net.wifi.WifiInfo.mSSID.set(info, ssid);
        }
        return info;
    }

    private static DhcpInfo createDhcpInfo(IPInfo ip) {
        final DhcpInfo info = new DhcpInfo();
        if (ip != null) {
            info.ipAddress = ip.ip_hex;
            info.netmask = ip.netmask_hex;
        }
        info.dns1 = 0x04040404;
        info.dns2 = 0x08080808;
        return info;
    }

    private static IPInfo getIPInfo() {
        try {
            final List<NetworkInterface> interfaces =
                    Collections.list(NetworkInterface.getNetworkInterfaces());
            for (NetworkInterface intf : interfaces) {
                final List<InetAddress> addrs = Collections.list(intf.getInetAddresses());
                for (InetAddress addr : addrs) {
                    if (!addr.isLoopbackAddress()) {
                        final String sAddr = addr.getHostAddress().toUpperCase();
                        if (isIPv4Address(sAddr)) {
                            final IPInfo info = new IPInfo();
                            info.addr = addr;
                            info.intf = intf;
                            info.ip = sAddr;
                            info.ip_hex = inetAddressToHex(addr);
                            info.netmask_hex = netmaskToHex(
                                    intf.getInterfaceAddresses().get(0).getNetworkPrefixLength());
                            return info;
                        }
                    }
                }
            }
        } catch (SocketException e) {
            Log.w(TAG, "unable to enumerate network interfaces", e);
        }
        return null;
    }

    private static boolean isIPv4Address(String input) {
        final Pattern ipv4Pattern = Pattern.compile(
                "^(25[0-5]|2[0-4]\\d|[0-1]?\\d?\\d)(\\.(25[0-5]|2[0-4]\\d|[0-1]?\\d?\\d)){3}$");
        return ipv4Pattern.matcher(input).matches();
    }

    private static int netmaskToHex(int netmaskSlash) {
        int r = 0;
        int b = 1;
        for (int i = 0; i < netmaskSlash; i++, b = b << 1) {
            r |= b;
        }
        return r;
    }

    private static int inetAddressToHex(InetAddress a) {
        int result = 0;
        final byte[] b = a.getAddress();
        for (int i = 0; i < 4; i++) {
            result |= (b[i] & 0xff) << (8 * i);
        }
        return result;
    }

    /**
     * {@code getWifiEnabledState()}：伪造时恒「已启用」。
     */
    static final class FakeWifiStateHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!DeviceConfig.get().hasFakeWifi()) {
                return null;
            }
            return WifiManager.WIFI_STATE_ENABLED;
        }
    }

    /**
     * {@code getDhcpInfo(String packageName)}：伪造时给合成 DHCP 信息。
     */
    static final class GetDhcpInfoHook extends BinderMethodHook {
        private static final String METHOD = "getDhcpInfo";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeWifi()) {
                return createDhcpInfo(getIPInfo());
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        /**
         * 真实服务可能没有可用的 DHCP 信息（返回 null）：改写后的调用结果要照实写回。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // ---------------------------------------------------------------- 伪造数据

    /**
     * {@code getConnectionInfo(String callingPackage, String callingFeatureId)}。
     *
     * <p>伪造时直接给 {@link #createWifiInfo()}；否则问真实服务，并把 MAC / BSSID 抹成
     * 固定不可路由值 —— 即使没配伪造档案也不能把宿主的真实硬件地址漏给访客。SSID 保持原样，
     * 否则依赖「当前连的是哪个网络」的应用会全部失配。</p>
     */
    static final class GetConnectionInfoHook extends BinderMethodHook {
        private static final String METHOD = "getConnectionInfo";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeWifi()) {
                return createWifiInfo();
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
            final Object result = NativeCalls.callQuietly(SERVICE, METHOD, args);
            if (result != null) {
                final DeviceConfig config = DeviceConfig.get();
                if (mirror.android.net.wifi.WifiInfo.mMacAddress != null) {
                    mirror.android.net.wifi.WifiInfo.mMacAddress.set(
                            result, config.wifiMacOr(DeviceConfig.DEFAULT_MAC));
                }
                if (mirror.android.net.wifi.WifiInfo.mBSSID != null) {
                    mirror.android.net.wifi.WifiInfo.mBSSID.set(
                            result, config.wifiBssidOrDefault());
                }
            }
            return result;
        }

        /**
         * 真实值可能是 null（未连接任何网络），而改写后的参数必须生效 ——
         * 否则「返回 null 即不认领」会退回带访客包名的原始转发（契约 §6.1 反向条款）。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code getScanResults(String callingPackage, String callingFeatureId)}。
     */
    static final class GetScanResultsHook extends BinderMethodHook {
        private static final String METHOD = "getScanResults";

        @Override
        protected Object beforeHook(Object[] args) {
            if (DeviceConfig.get().hasFakeWifi()) {
                return new ArrayList<ScanResult>();
            }
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, METHOD, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code acquireWifiLock} / {@code updateWifiLockWorkSource} / {@code startScan}：
     * 先清掉 {@code WorkSource} 参数（可选再还原 callingPackage），再问真实服务。
     */
    static final class RemoveWorkSourceHook extends BinderMethodHook {

        private final String methodName;
        private final boolean rewriteCallingPkg;

        RemoveWorkSourceHook(String methodName, boolean rewriteCallingPkg) {
            this.methodName = methodName;
            this.rewriteCallingPkg = rewriteCallingPkg;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null) {
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof WorkSource) {
                        args[i] = null;
                        break;
                    }
                }
            }
            if (rewriteCallingPkg) {
                MethodParameterUtils.replaceFirstAppPkg(args);
            }
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        /**
         * {@code updateWifiLockWorkSource} 返回 void：真实调用成功时的 null 也算「已处理」。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code setWifiEnabled} / {@code startLocalOnlyHotspot}：只做 callingPackage 还原。
     */
    static final class ReplaceCallingPkgHook extends BinderMethodHook {

        private final String methodName;

        ReplaceCallingPkgHook(String methodName) {
            this.methodName = methodName;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            MethodParameterUtils.replaceFirstAppPkg(args);
            return NativeCalls.callQuietly(SERVICE, methodName, args);
        }

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code getWifiApConfiguration()}：优先返回真实已配置的热点档案，没有就造一个合成档案。
     *
     * <p>旧实现是先用 {@code WifiManager#getConfiguredNetworks()} 找一个，再退回合成值；
     * 现在直接问真实 {@code IWifiManager} —— 不再绕 {@code WifiManager} 单例，
     * 也就不会因为「宿主的 WifiManager 缓存已坏」而整条 hook 失败。</p>
     */
    static final class GetWifiApConfigurationHook extends BinderMethodHook {
        private static final String METHOD = "getWifiApConfiguration";

        @Override
        protected Object beforeHook(Object[] args) {
            final Object real = NativeCalls.callQuietly(SERVICE, METHOD, args);
            if (real instanceof WifiConfiguration) {
                return real;
            }
            final WifiConfiguration config = new WifiConfiguration();
            config.SSID = "AndroidAP_" + (new Random().nextInt(9000) + 1000);
            config.allowedKeyManagement.set(4);
            final String uuid = UUID.randomUUID().toString();
            config.preSharedKey = uuid.substring(0, 8) + uuid.substring(9, 13);
            return config;
        }

        /**
         * 恒返回非 null（最差也是合成档案），所以 null 不会出现；声明只为语义完整。
         */
        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    /**
     * {@code setWifiApConfiguration(WifiConfiguration, String packageName)}。
     *
     * <p>旧实现是 {@code ResultStaticMethodHook("setWifiApConfiguration", 0)}，即「直接回答 0」。
     * AOSP 16 的返回类型是 {@code boolean}，0 对应 {@code false}，这里保持同一语义。
     * 不改判成 true：那会让应用以为热点配置真的写进去了。</p>
     */
    static final class FakeApConfigHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return Boolean.FALSE;
        }
    }

    private static final class IPInfo {
        NetworkInterface intf;
        InetAddress addr;
        String ip;
        int ip_hex;
        int netmask_hex;
    }
}
