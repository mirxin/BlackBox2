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
package xin.micro.blackbox.client.config;

/**
 * Per-guest-process fake device identity config. Defaults keep blank identifiers.
 */
public final class DeviceConfig {

    public static final String DEFAULT_MAC = "02:00:00:00:00:00";
    public static final String DEFAULT_BSSID = "02:00:00:00:00:00";

    private static final DeviceConfig INSTANCE = new DeviceConfig();

    public volatile boolean enable = false;
    public volatile String deviceId;
    public volatile String iccId;
    public volatile String wifiMac;
    public volatile String wifiBssid;
    public volatile String wifiSsid;
    public volatile String bluetoothMac;
    public volatile String subscriberId;
    public volatile boolean blockProblematicClasses = true;
    public volatile boolean skipAntiDetectProviders = true;
    public volatile boolean fakeLocationEnabled = false;
    public volatile double latitude;
    public volatile double longitude;

    private DeviceConfig() {
    }

    public static DeviceConfig get() {
        return INSTANCE;
    }

    public boolean hasDeviceId() {
        return enable && deviceId != null && !deviceId.isEmpty();
    }

    public boolean hasIccId() {
        return enable && iccId != null && !iccId.isEmpty();
    }

    public boolean hasWifiMac() {
        return enable && wifiMac != null && !wifiMac.isEmpty();
    }

    public boolean hasBluetoothMac() {
        return enable && bluetoothMac != null && !bluetoothMac.isEmpty();
    }

    public boolean hasSubscriberId() {
        return subscriberId != null && !subscriberId.isEmpty();
    }

    public boolean hasFakeWifi() {
        return enable && (hasWifiMac()
                || (wifiBssid != null && !wifiBssid.isEmpty())
                || (wifiSsid != null && !wifiSsid.isEmpty()));
    }

    public String wifiMacOr(String fallback) {
        return hasWifiMac() ? wifiMac : fallback;
    }

    public String wifiBssidOrDefault() {
        return wifiBssid != null && !wifiBssid.isEmpty() ? wifiBssid : DEFAULT_BSSID;
    }

    public String wifiSsidOr(String fallback) {
        return wifiSsid != null && !wifiSsid.isEmpty() ? wifiSsid : fallback;
    }

    public String bluetoothMacOr(String fallback) {
        return hasBluetoothMac() ? bluetoothMac : fallback;
    }

    public boolean hasFakeLocation() {
        return fakeLocationEnabled;
    }
}
