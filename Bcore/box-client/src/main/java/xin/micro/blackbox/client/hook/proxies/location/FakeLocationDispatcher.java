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
package xin.micro.blackbox.client.hook.proxies.location;

import android.location.Location;

import java.util.ArrayList;
import java.util.List;
import java.util.Timer;
import java.util.TimerTask;

import xin.micro.blackbox.client.config.DeviceConfig;

// Pushes the configured fake location to registered listener transports while fake location is on.
// Known: Android 16 renamed ListenerTransport, so mirror.onLocationChanged is null there.
final class FakeLocationDispatcher {

    private static final FakeLocationDispatcher INSTANCE = new FakeLocationDispatcher();
    private final List<Object> transports = new ArrayList<>();
    private final List<Object> statusTransports = new ArrayList<>();
    private final List<Object> nmeaTransports = new ArrayList<>();
    private final Timer timer = new Timer("BB-FakeLocation", true);
    private final TimerTask task = new TimerTask() {
        @Override
        public void run() {
            dispatch();
        }
    };
    private boolean running;

    private FakeLocationDispatcher() {
    }

    static FakeLocationDispatcher get() {
        return INSTANCE;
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
                // Dead transport; it is dropped on removeUpdates.
            }
        }
        double latitude = location.getLatitude();
        double longitude = location.getLongitude();
        List<Object> statusTransports;
        synchronized (this.statusTransports) {
            statusTransports = new ArrayList<>(this.statusTransports);
        }
        for (Object transport : statusTransports) {
            FakeGpsStatus.invokeSvStatusChanged(transport);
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
