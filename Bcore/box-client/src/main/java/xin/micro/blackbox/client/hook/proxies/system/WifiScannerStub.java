package xin.micro.blackbox.client.hook.proxies.system;

import android.net.wifi.IWifiScanner;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Messenger;

import java.util.ArrayList;

import mirror.android.net.wifi.WifiScanner;
import mirror.android.os.ServiceManager;
import xin.micro.blackbox.client.hook.BinderInvocationStub;

/**
 * Ported from VirtualBox {@code com.fun.vbox.client.hook.proxies.system.WifiScannerStub}.
 *
 * <p>An empty Wi-Fi scanner is a workaround so GMS can run inside a vapp. Only installed when the
 * ROM has no {@code wifiscanner} service.</p>
 */
public class WifiScannerStub extends BinderInvocationStub {

    private static final String SERVICE_NAME = "wifiscanner";
    private static final String DEFAULT_CHANNELS_KEY = "get_available_channels_extra";

    private static final EmptyWifiScannerImpl sEmpty = new EmptyWifiScannerImpl();

    public WifiScannerStub() {
        super(sEmpty);
    }

    @Override
    protected Object getWho() {
        return sEmpty;
    }

    @Override
    protected void inject(Object baseInvocation, Object proxyInvocation) {
        if (ServiceManager.checkService != null && ServiceManager.checkService.call(SERVICE_NAME) == null) {
            replaceSystemService(SERVICE_NAME);
        }
    }

    @Override
    public boolean isBadEnv() {
        return false;
    }

    static class EmptyWifiScannerImpl extends IWifiScanner.Stub {

        private final Handler mHandler = new Handler(Looper.getMainLooper());

        @Override
        public Messenger getMessenger() {
            return new Messenger(mHandler);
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
