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

    private final List<Object> transports = new ArrayList<>();
    private final List<Object> statusTransports = new ArrayList<>();
    private final List<Object> nmeaTransports = new ArrayList<>();
    private final Timer timer = new Timer("BB-FakeLocation", true);
    private boolean running;

    private final TimerTask task = new TimerTask() {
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
        synchronized (transports) {
            if (!transports.contains(transport)) {
                transports.add(transport);
            }
        }
        synchronized (this) {
            if (!running) {
                running = true;
                timer.scheduleAtFixedRate(task, 1000, 1000);
            }
        }
    }

    void remove(Object transport) {
        if (transport == null) {
            return;
        }
        synchronized (transports) {
            transports.remove(transport);
        }
    }

    void addStatus(Object transport) {
        addToList(statusTransports, transport);
    }

    void removeStatus(Object transport) {
        removeFromList(statusTransports, transport);
    }

    void addNmea(Object transport) {
        addToList(nmeaTransports, transport);
    }

    void removeNmea(Object transport) {
        removeFromList(nmeaTransports, transport);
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
        synchronized (transports) {
            transports.clear();
        }
        synchronized (statusTransports) {
            statusTransports.clear();
        }
        synchronized (nmeaTransports) {
            nmeaTransports.clear();
        }
    }

    private void dispatch() {
        if (!DeviceConfig.get().hasFakeLocation()) {
            clear();
            return;
        }
        List<Object> snapshot;
        synchronized (transports) {
            if (transports.isEmpty()) {
                return;
            }
            snapshot = new ArrayList<>(transports);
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
        synchronized (this.statusTransports) {
            statusTransports = new ArrayList<>(this.statusTransports);
        }
        for (Object transport : statusTransports) {
            FakeGpsStatus.invokeSvStatusChanged(transport, latitude, longitude);
        }
        List<Object> nmeaTransports;
        synchronized (this.nmeaTransports) {
            nmeaTransports = new ArrayList<>(this.nmeaTransports);
        }
        for (Object transport : nmeaTransports) {
            FakeGpsStatus.invokeNmeaReceived(transport, latitude, longitude);
        }
    }
}
