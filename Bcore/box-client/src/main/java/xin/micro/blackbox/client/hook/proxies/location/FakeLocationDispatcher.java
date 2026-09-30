package xin.micro.blackbox.client.hook.proxies.location;

import android.location.Location;

import java.util.ArrayList;
import java.util.List;
import java.util.Timer;
import java.util.TimerTask;

import xin.micro.blackbox.client.config.DeviceConfig;

/**
 * Ported from VirtualBox {@code location.GPSListenerThread}: while fake location is enabled, a
 * background timer pushes the configured fake {@link Location} to every registered
 * {@code LocationManager$ListenerTransport}.
 *
 * <p>BlackBox previously dropped {@code requestLocationUpdates} entirely when fake location was on.
 * This makes the fake location actually reach listeners. Only the location callback is delivered;
 * GNSS status / NMEA callbacks are not (VirtualBox's {@code MockLocationHelper} would need the
 * SvStatus/NMEA construction, which is not ported).</p>
 */
final class FakeLocationDispatcher {

    private static final FakeLocationDispatcher INSTANCE = new FakeLocationDispatcher();

    static FakeLocationDispatcher get() {
        return INSTANCE;
    }

    private final List<Object> mTransports = new ArrayList<>();
    private final List<Object> mStatusTransports = new ArrayList<>();
    private final List<Object> mNmeaTransports = new ArrayList<>();
    private final Timer mTimer = new Timer("BB-FakeLocation", true);
    private boolean mRunning;

    private final TimerTask mTask = new TimerTask() {
        @Override
        public void run() {
            dispatch();
        }
    };

    private FakeLocationDispatcher() {
    }

    void add(Object transport) {
        if (transport == null) {
            return;
        }
        if (!DeviceConfig.get().hasFakeLocation()) {
            return;
        }
        synchronized (mTransports) {
            if (!mTransports.contains(transport)) {
                mTransports.add(transport);
            }
        }
        synchronized (this) {
            if (!mRunning) {
                mRunning = true;
                mTimer.scheduleAtFixedRate(mTask, 1000, 1000);
            }
        }
    }

    void remove(Object transport) {
        if (transport == null) {
            return;
        }
        synchronized (mTransports) {
            mTransports.remove(transport);
        }
    }

    void addStatus(Object transport) {
        addToList(mStatusTransports, transport);
    }

    void removeStatus(Object transport) {
        removeFromList(mStatusTransports, transport);
    }

    void addNmea(Object transport) {
        addToList(mNmeaTransports, transport);
    }

    void removeNmea(Object transport) {
        removeFromList(mNmeaTransports, transport);
    }

    private static void addToList(List<Object> list, Object item) {
        if (item == null) {
            return;
        }
        synchronized (list) {
            if (!list.contains(item)) {
                list.add(item);
            }
        }
    }

    private static void removeFromList(List<Object> list, Object item) {
        if (item == null) {
            return;
        }
        synchronized (list) {
            list.remove(item);
        }
    }

    void clear() {
        synchronized (mTransports) {
            mTransports.clear();
        }
        synchronized (mStatusTransports) {
            mStatusTransports.clear();
        }
        synchronized (mNmeaTransports) {
            mNmeaTransports.clear();
        }
    }

    private void dispatch() {
        if (!DeviceConfig.get().hasFakeLocation()) {
            clear();
            return;
        }
        List<Object> snapshot;
        synchronized (mTransports) {
            if (mTransports.isEmpty()) {
                return;
            }
            snapshot = new ArrayList<>(mTransports);
        }
        Location location = LocationManagerStub.createFakeLocation();
        for (Object transport : snapshot) {
            try {
                if (mirror.android.location.LocationManager.ListenerTransport.onLocationChanged != null) {
                    mirror.android.location.LocationManager.ListenerTransport.onLocationChanged
                            .call(transport, location);
                }
            } catch (Throwable ignored) {
                // a dead transport; it will be dropped on removeUpdates
            }
        }
        double latitude = location.getLatitude();
        double longitude = location.getLongitude();
        List<Object> statusTransports;
        synchronized (mStatusTransports) {
            statusTransports = new ArrayList<>(mStatusTransports);
        }
        for (Object transport : statusTransports) {
            FakeGpsStatus.invokeSvStatusChanged(transport, latitude, longitude);
        }
        List<Object> nmeaTransports;
        synchronized (mNmeaTransports) {
            nmeaTransports = new ArrayList<>(mNmeaTransports);
        }
        for (Object transport : nmeaTransports) {
            FakeGpsStatus.invokeNmeaReceived(transport, latitude, longitude);
        }
    }
}
