package xin.micro.blackbox.client.hook.proxies.wifi;

import android.content.Context;
import android.net.DhcpInfo;
import android.net.wifi.ScanResult;
import android.net.wifi.SupplicantState;
import android.net.wifi.WifiConfiguration;
import android.net.wifi.WifiInfo;
import android.os.Build;
import android.os.IInterface;
import android.os.WorkSource;

import java.lang.reflect.Method;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.net.SocketException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Random;
import java.util.UUID;
import java.util.regex.Pattern;

import mirror.android.net.wifi.IWifiManager;
import mirror.android.net.wifi.WifiSsid;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.config.DeviceConfig;
import xin.micro.blackbox.client.hook.BinderInvocationStub;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.wifi.WifiManagerStub}.
 *
 * <p>BlackBox previously had no Wi-Fi hook at all. This port adds VirtualBox's calling-package
 * rewrites, WorkSource removal, synthetic {@code getWifiApConfiguration}, and — when
 * {@link DeviceConfig#hasFakeWifi()} — the fake {@code getConnectionInfo} / {@code createDhcpInfo} /
 * {@code getScanResults} answers. Fake data is opt-in; when disabled the real values (with the
 * calling package rewritten) are returned, so behaviour is unchanged.</p>
 */
public class WifiManagerStub extends BinderInvocationStub {

    public WifiManagerStub() {
        super(ServiceManager.getService.call(Context.WIFI_SERVICE));
    }

    @Override
    protected Object getWho() {
        return IWifiManager.Stub.asInterface.call(ServiceManager.getService.call(Context.WIFI_SERVICE));
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        replaceSystemService(Context.WIFI_SERVICE);
        android.net.wifi.WifiManager wifiManager = (android.net.wifi.WifiManager)
                ProcessCore.getInstance().getContext().getSystemService(Context.WIFI_SERVICE);
        try {
            if (mirror.android.net.wifi.WifiManager.mService != null) {
                mirror.android.net.wifi.WifiManager.mService.set(wifiManager, (IInterface) proxyInvocation);
            } else if (mirror.android.net.wifi.WifiManager.sService != null) {
                mirror.android.net.wifi.WifiManager.sService.set((IInterface) proxyInvocation);
            }
        } catch (Throwable e) {
            e.printStackTrace();
        }
    }

    @Override
    protected void onBindMethod() {
        super.onBindMethod();
        addMethodHook(new StaticMethodHook("isWifiEnabled") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeWifi()) {
                    return true;
                }
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new StaticMethodHook("getWifiEnabledState") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeWifi()) {
                    return android.net.wifi.WifiManager.WIFI_STATE_ENABLED;
                }
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new StaticMethodHook("createDhcpInfo") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeWifi()) {
                    return createDhcpInfo(getIPInfo());
                }
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new StaticMethodHook("getConnectionInfo") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeWifi()) {
                    return createWifiInfo();
                }
                MethodParameterUtils.replaceFirstAppPkg(args);
                Object result = super.hook(who, method, args);
                // Always hide the host's real hardware identifiers. Even without a configured fake
                // profile the MAC/BSSID are replaced by a fixed non-routable value, matching
                // BlackBox's Bluetooth policy; only the SSID is left untouched so apps that key on
                // the connected network keep working.
                DeviceConfig config = DeviceConfig.get();
                if (result != null) {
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
        });
        addMethodHook(new StaticMethodHook("getScanResults") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                if (DeviceConfig.get().hasFakeWifi()) {
                    return new ArrayList<ScanResult>();
                }
                MethodParameterUtils.replaceFirstAppPkg(args);
                return super.hook(who, method, args);
            }
        });
        addMethodHook(new ReplaceCallingPkgMethodHook("getBatchedScanResults"));
        addMethodHook(new RemoveWorkSourceMethodHook("acquireWifiLock"));
        addMethodHook(new RemoveWorkSourceMethodHook("updateWifiLockWorkSource"));
        if (Build.VERSION.SDK_INT > Build.VERSION_CODES.LOLLIPOP) {
            addMethodHook(new RemoveWorkSourceMethodHook("startLocationRestrictedScan"));
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.KITKAT) {
            addMethodHook(new RemoveWorkSourceMethodHook("requestBatchedScan"));
        }
        addMethodHook(new ReplaceCallingPkgMethodHook("setWifiEnabled"));
        addMethodHook(new GetWifiApConfiguration());
        addMethodHook(new ResultStaticMethodHook("setWifiApConfiguration", 0));
        addMethodHook(new ReplaceCallingPkgMethodHook("startLocalOnlyHotspot"));

        // startScan 只需注册一次：两支持续各自的回调都做「去 WorkSource」，
        // Oreo+ 额外把 callingPackage 换宿主。if/else-if 的分支本身没有重复注册，
        // 这里保留注释是为了提醒：若将来在前面再加一处 addMethodHook("startScan")，
        // 就会因 Map.put 语义静默覆盖掉这里的包名改写。
        if (BuildCompat.isOreo()) {
            addMethodHook(new RemoveWorkSourceMethodHook("startScan") {
                @Override
                protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                    MethodParameterUtils.replaceFirstAppPkg(args);
                    return super.hook(who, method, args);
                }
            });
        } else if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.KITKAT) {
            addMethodHook(new RemoveWorkSourceMethodHook("startScan"));
        }
    }

    private static class RemoveWorkSourceMethodHook extends StaticMethodHook {
        RemoveWorkSourceMethodHook(String name) {
            super(name);
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null) {
                for (int i = 0; i < args.length; i++) {
                    if (args[i] instanceof WorkSource) {
                        args[i] = null;
                        break;
                    }
                }
            }
            return super.hook(who, method, args);
        }
    }

    private static class GetWifiApConfiguration extends StaticMethodHook {
        GetWifiApConfiguration() {
            super("getWifiApConfiguration");
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            try {
                android.net.wifi.WifiManager wifiManager = (android.net.wifi.WifiManager)
                        ProcessCore.getInstance().getContext().getApplicationContext()
                                .getSystemService(Context.WIFI_SERVICE);
                List<WifiConfiguration> configurations = wifiManager.getConfiguredNetworks();
                if (configurations != null && !configurations.isEmpty()) {
                    return configurations.get(0);
                }
            } catch (Throwable ignored) {
                // fall through to a synthetic configuration
            }
            WifiConfiguration wifiConfiguration = new WifiConfiguration();
            wifiConfiguration.SSID = "AndroidAP_" + (new Random().nextInt(9000) + 1000);
            wifiConfiguration.allowedKeyManagement.set(4);
            String uuid = UUID.randomUUID().toString();
            wifiConfiguration.preSharedKey = uuid.substring(0, 8) + uuid.substring(9, 13);
            return wifiConfiguration;
        }
    }

    // ---------------------------------------------------------------------------------------------
    // Fake Wi-Fi data, ported from VirtualBox WifiManagerStub (createWifiInfo / createDhcpInfo /
    // getIPInfo). The fake values come from DeviceConfig instead of SettingConfig.FakeWifiStatus.
    // ---------------------------------------------------------------------------------------------

    private static WifiInfo createWifiInfo() {
        if (mirror.android.net.wifi.WifiInfo.ctor == null) {
            return null;
        }
        DeviceConfig config = DeviceConfig.get();
        WifiInfo info = mirror.android.net.wifi.WifiInfo.ctor.newInstance();
        IPInfo ip = getIPInfo();
        InetAddress address = ip != null ? ip.addr : null;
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
            mirror.android.net.wifi.WifiInfo.mMacAddress.set(info, config.wifiMacOr(DeviceConfig.DEFAULT_MAC));
        }
        if (mirror.android.net.wifi.WifiInfo.mIpAddress != null) {
            mirror.android.net.wifi.WifiInfo.mIpAddress.set(info, address);
        }
        if (mirror.android.net.wifi.WifiInfo.mLinkSpeed != null) {
            mirror.android.net.wifi.WifiInfo.mLinkSpeed.set(info, 65);
        }
        if (Build.VERSION.SDK_INT >= 21 && mirror.android.net.wifi.WifiInfo.mFrequency != null) {
            mirror.android.net.wifi.WifiInfo.mFrequency.set(info, 5000);
        }
        if (mirror.android.net.wifi.WifiInfo.mRssi != null) {
            mirror.android.net.wifi.WifiInfo.mRssi.set(info, 200);
        }
        String ssid = config.wifiSsidOr("AndroidAP");
        if (mirror.android.net.wifi.WifiInfo.mWifiSsid != null && WifiSsid.createFromAsciiEncoded != null) {
            mirror.android.net.wifi.WifiInfo.mWifiSsid.set(info, WifiSsid.createFromAsciiEncoded.call(ssid));
        } else if (mirror.android.net.wifi.WifiInfo.mSSID != null) {
            mirror.android.net.wifi.WifiInfo.mSSID.set(info, ssid);
        }
        return info;
    }

    private static DhcpInfo createDhcpInfo(IPInfo ip) {
        DhcpInfo info = new DhcpInfo();
        if (ip != null) {
            info.ipAddress = ip.ip_hex;
            info.netmask = ip.netmask_hex;
        }
        info.dns1 = 0x04040404;
        info.dns2 = 0x08080808;
        return info;
    }

    private static final class IPInfo {
        NetworkInterface intf;
        InetAddress addr;
        String ip;
        int ip_hex;
        int netmask_hex;
    }

    private static IPInfo getIPInfo() {
        try {
            List<NetworkInterface> interfaces = Collections.list(NetworkInterface.getNetworkInterfaces());
            for (NetworkInterface intf : interfaces) {
                List<InetAddress> addrs = Collections.list(intf.getInetAddresses());
                for (InetAddress addr : addrs) {
                    if (!addr.isLoopbackAddress()) {
                        String sAddr = addr.getHostAddress().toUpperCase();
                        if (isIPv4Address(sAddr)) {
                            IPInfo info = new IPInfo();
                            info.addr = addr;
                            info.intf = intf;
                            info.ip = sAddr;
                            info.ip_hex = InetAddress_to_hex(addr);
                            info.netmask_hex = netmask_to_hex(
                                    intf.getInterfaceAddresses().get(0).getNetworkPrefixLength());
                            return info;
                        }
                    }
                }
            }
        } catch (SocketException e) {
            e.printStackTrace();
        }
        return null;
    }

    private static boolean isIPv4Address(String input) {
        Pattern ipv4Pattern = Pattern.compile(
                "^(25[0-5]|2[0-4]\\d|[0-1]?\\d?\\d)(\\.(25[0-5]|2[0-4]\\d|[0-1]?\\d?\\d)){3}$");
        return ipv4Pattern.matcher(input).matches();
    }

    private static int netmask_to_hex(int netmaskSlash) {
        int r = 0;
        int b = 1;
        for (int i = 0; i < netmaskSlash; i++, b = b << 1) {
            r |= b;
        }
        return r;
    }

    private static int InetAddress_to_hex(InetAddress a) {
        int result = 0;
        byte[] b = a.getAddress();
        for (int i = 0; i < 4; i++) {
            result |= (b[i] & 0xff) << (8 * i);
        }
        return result;
    }
}
