package xin.micro.blackbox.client.config;

/**
 * Minimal BlackBox stand-in for VirtualBox's {@code com.fun.vbox.remote.VDeviceConfig} and
 * {@code SettingConfig.FakeWifiStatus}.
 *
 * <p>VirtualBox's Bluetooth / Wi-Fi / phone-info proxies source their fake hardware identifiers
 * from these configs. BlackBox had no equivalent, which is why those fake code paths could not be
 * ported. This holder lives in the virtual-app process (one process per vapp), so a plain process
 * singleton is equivalent to VirtualBox's per-client config.</p>
 *
 * <p>Defaults to disabled: while {@link #enable} is {@code false} the proxies keep BlackBox's
 * existing privacy-preserving behaviour (blank identifiers / fixed non-routable Bluetooth MAC).
 * Set the fields and {@link #enable} to expose a consistent fake device fingerprint.</p>
 */
public final class DeviceConfig {

    public static final String DEFAULT_MAC = "02:00:00:00:00:00";
    public static final String DEFAULT_BSSID = "02:00:00:00:00:00";

    private static final DeviceConfig INSTANCE = new DeviceConfig();

    private DeviceConfig() {
    }

    public static DeviceConfig get() {
        return INSTANCE;
    }

    /** Master switch, mirroring {@code VDeviceConfig.enable}. */
    public volatile boolean enable = false;

    /** Fake IMEI / MEID ({@code getDeviceId*} family). */
    public volatile String deviceId;

    /** Fake ICCID ({@code getIccSerialNumber*} family). */
    public volatile String iccId;

    /** Fake Wi-Fi MAC address. */
    public volatile String wifiMac;

    /** Fake Wi-Fi BSSID. */
    public volatile String wifiBssid;

    /** Fake Wi-Fi SSID. */
    public volatile String wifiSsid;

    /** Fake Bluetooth MAC address. */
    public volatile String bluetoothMac;

    /** Whether {@code LocationManager} should return a fake location. */
    public volatile boolean fakeLocationEnabled = false;

    /** Fake latitude, used when {@link #fakeLocationEnabled} is set. */
    public volatile double latitude;

    /** Fake longitude, used when {@link #fakeLocationEnabled} is set. */
    public volatile double longitude;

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

    /**
     * Whether the Wi-Fi proxies should present a fully fake connection, mirroring a non-null
     * VirtualBox {@code SettingConfig.FakeWifiStatus}.
     */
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

    /**
     * Whether the location proxies should answer with the fake location. Independent of
     * {@link #enable} so location spoofing can be enabled on its own.
     */
    public boolean hasFakeLocation() {
        return fakeLocationEnabled;
    }
}
