package xin.micro.blackbox.client.hook.proxies.system;

import android.net.wifi.IWifiScanner;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Messenger;

import java.util.ArrayList;
import java.util.Map;

import mirror.android.net.wifi.WifiScanner;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.IInjectHook;
import xin.micro.blackbox.utils.Slog;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.system.WifiScannerStub}.
 *
 * <p>An empty Wi-Fi scanner is a workaround so GMS can run inside a vapp. Only installed when the
 * ROM has no {@code wifiscanner} service.</p>
 *
 * <p>迁移说明：按契约 §7.1 改成不继承代理基类的普通类，{@link #inject()} 只在
 * {@code ServiceManager.checkService("wifiscanner") == null} 时把真实 Binder 子类
 * {@link IWifiScanner.Stub} 的子类塞进 {@code ServiceManager.sCache}，
 * 不再产生 {@code java.lang.reflect.Proxy}。{@link IInjectHook} 仅用于留在
 * {@code HookManager.injectors} 里。</p>
 */
public final class WifiScannerStub implements IInjectHook {

    private static final String TAG = "WifiScannerStub";
    private static final String SERVICE_NAME = "wifiscanner";
    private static final String DEFAULT_CHANNELS_KEY = "get_available_channels_extra";

    public WifiScannerStub() {
    }

    public static void inject() {
        try {
            if (ServiceManager.checkService == null
                    || ServiceManager.checkService.call(SERVICE_NAME) != null) {
                return;
            }
            Map<String, IBinder> cache = ServiceManager.sCache != null
                    ? ServiceManager.sCache.get() : null;
            if (cache == null) {
                Slog.w(TAG, "ServiceManager.sCache unavailable, cannot install empty "
                        + SERVICE_NAME);
                return;
            }
            cache.put(SERVICE_NAME, new EmptyWifiScannerImpl());
        } catch (Throwable t) {
            Slog.w(TAG, "unable to install empty " + SERVICE_NAME + " service", t);
        }
    }

    @Override
    public void injectHook() {
        inject();
    }

    static final class EmptyWifiScannerImpl extends IWifiScanner.Stub {

        private final Handler handler = new Handler(Looper.getMainLooper());

        @Override
        public Messenger getMessenger() {
            return new Messenger(handler);
        }

        @Override
        public Bundle getAvailableChannels(int band) {
            Bundle bundle = new Bundle();
            String key = WifiScanner.GET_AVAILABLE_CHANNELS_EXTRA != null
                    ? WifiScanner.GET_AVAILABLE_CHANNELS_EXTRA.get() : DEFAULT_CHANNELS_KEY;
            if (key == null) {
                key = DEFAULT_CHANNELS_KEY;
            }
            bundle.putIntegerArrayList(key, new ArrayList<Integer>(0));
            return bundle;
        }
    }
}
