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
import xin.micro.blackbox.client.hook.ReplaceFirstPkgHook;
import xin.micro.blackbox.client.hook.binder.NativeCalls;
import xin.micro.blackbox.client.utils.MethodParameterUtils;

/**
 * {@code IWifiManager} hooks. Fake Wi-Fi answers synthetic data; otherwise callingPackage is
 * rewritten to the host package and MAC/BSSID are always masked.
 */
public final class WifiManagerStub {
    private static final String TAG = "WifiManagerStub";

    private static final String DESCRIPTOR = "android.net.wifi.IWifiManager";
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
            hooks.put("setWifiEnabled", new ReplaceFirstPkgHook(SERVICE, "setWifiEnabled"));
            hooks.put("startScan", new RemoveWorkSourceHook("startScan", true));
            hooks.put("getWifiApConfiguration", new GetWifiApConfigurationHook());
            hooks.put("setWifiApConfiguration", new FakeApConfigHook());
            hooks.put("startLocalOnlyHotspot", new ReplaceFirstPkgHook(SERVICE, "startLocalOnlyHotspot"));

            NativeBinderRegistry.register(
                    new NativeBinderRegistry.Interface(DESCRIPTOR, interfaceClass, hooks));
        } catch (Throwable t) {
            // Registration must not break HookManager.init().
            Log.e(TAG, "unable to register wifi hooks", t);
        }
    }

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

    static final class FakeWifiStateHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!DeviceConfig.get().hasFakeWifi()) {
                return null;
            }
            return WifiManager.WIFI_STATE_ENABLED;
        }
    }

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

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // MAC/BSSID always masked; SSID kept so apps still match the connected network.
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

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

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

    // WorkSource nulled so the host uid is used (optional callingPackage rewrite).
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

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // Real AP config if available, else a synthetic one.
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

        @Override
        protected boolean returnsNullResult() {
            return true;
        }
    }

    // AOSP 16 returns boolean; false matches the old int 0 answer.
    static final class FakeApConfigHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            return Boolean.FALSE;
        }
    }

    private static final class IPInfo {
        InetAddress addr;
        int ip_hex;
        int netmask_hex;
    }
}
