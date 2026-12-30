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
package xin.micro.blackbox.client.stub;

import static android.app.Service.START_NOT_STICKY;

import android.app.Service;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.content.res.Configuration;
import android.os.IBinder;
import android.util.Log;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.stub.record.ServiceRecord;
import xin.micro.blackbox.client.stub.record.StubServiceRecord;
import xin.micro.blackbox.entity.UnbindRecord;

public class ClientServiceManager {
    public static final String TAG = "ClientServiceManager";

    private static final ClientServiceManager serviceManager = new ClientServiceManager();

    private final Map<Intent.FilterComparison, ServiceRecord> service = new HashMap<>();

    public static ClientServiceManager get() {
        return serviceManager;
    }

    public IBinder onBind(Intent proxyIntent) {
        StubServiceRecord serviceRecord = StubServiceRecord.create(proxyIntent);
        Intent intent = serviceRecord.serviceIntent;
        ServiceInfo serviceInfo = serviceRecord.serviceInfo;

        if (intent == null || serviceInfo == null)
            return null;

        Service service = getOrCreateService(intent, serviceInfo);
        intent.setExtrasClassLoader(service.getClassLoader());

        ServiceRecord record = findRecord(intent);
        record.incrementAndGetBindCount(intent);
        if (record.hasBinder(intent)) {
            if (record.isRebind()) {
                service.onRebind(intent);
                record.setRebind(false);
            }
            return record.getBinder(intent);
        }

        try {
            IBinder iBinder = service.onBind(intent);
            record.addBinder(intent, iBinder);
            return iBinder;
        } catch (Throwable e) {
            Log.w(TAG, "service.onBind failed", e);
        }
        return null;
    }

    public int onStartCommand(Intent proxyIntent, int flags, int startId) {
        StubServiceRecord stubRecord = StubServiceRecord.create(proxyIntent);
        if (stubRecord.serviceIntent == null || stubRecord.serviceInfo == null) {
            return START_NOT_STICKY;
        }

        Service service = getOrCreateService(stubRecord.serviceIntent, stubRecord.serviceInfo);
        stubRecord.serviceIntent.setExtrasClassLoader(service.getClassLoader());
        ServiceRecord record = findRecord(stubRecord.serviceIntent);
        record.setStartId(stubRecord.startId);
        try {
            int i = service.onStartCommand(stubRecord.serviceIntent, flags, stubRecord.startId);
            BActivityManager.get().onStartCommand(proxyIntent, stubRecord.userId);
            return i;
        } catch (Throwable e) {
            Log.w(TAG, "service.onStartCommand failed", e);
        }
        return START_NOT_STICKY;
    }

    // One failing virtual service must not stop the rest.
    private void forEachService(ServiceAction action) {
        for (ServiceRecord record : service.values()) {
            Service service = record.getService();
            if (service == null) {
                continue;
            }
            try {
                action.apply(service);
            } catch (Throwable e) {
                Log.w(TAG, "service lifecycle callback failed", e);
            }
        }
    }

    public void onDestroy() {
        forEachService(new ServiceAction() {
            @Override
            public void apply(Service service) {
                service.onDestroy();
            }
        });
        service.clear();
    }

    public void onConfigurationChanged(final Configuration newConfig) {
        forEachService(new ServiceAction() {
            @Override
            public void apply(Service service) {
                service.onConfigurationChanged(newConfig);
            }
        });
    }

    public void onLowMemory() {
        forEachService(new ServiceAction() {
            @Override
            public void apply(Service service) {
                service.onLowMemory();
            }
        });
    }

    public void onTrimMemory(final int level) {
        forEachService(new ServiceAction() {
            @Override
            public void apply(Service service) {
                service.onTrimMemory(level);
            }
        });
        Log.d(TAG, "onTrimMemory");
    }

    public boolean onUnbind(Intent proxyIntent) {
        StubServiceRecord stubRecord = StubServiceRecord.create(proxyIntent);
        if (stubRecord.serviceIntent == null || stubRecord.serviceInfo == null) {
            return false;
        }
        Intent intent = stubRecord.serviceIntent;

        try {
            UnbindRecord unbindRecord = BActivityManager.get().onServiceUnbind(proxyIntent, BClient.getUserId());
            if (unbindRecord == null)
                return false;

            Service service = getOrCreateService(stubRecord.serviceIntent, stubRecord.serviceInfo);
            stubRecord.serviceIntent.setExtrasClassLoader(service.getClassLoader());

            ServiceRecord record = findRecord(intent);

            boolean destroy = unbindRecord.getStartId() == 0;
            if (destroy || record.decreaseConnectionCount(intent)) {
                boolean b = service.onUnbind(intent);
                if (destroy) {
                    service.onDestroy();
                    BActivityManager.get().onServiceDestroy(proxyIntent, BClient.getUserId());
                    ClientServiceManager.this.service.remove(new Intent.FilterComparison(intent));
                }
                record.setRebind(true);
            }
        } catch (Throwable e) {
            Log.w(TAG, "service.onUnbind failed", e);
        }
        return false;
    }

    public IBinder peekService(Intent intent) {
        ServiceRecord record = findRecord(intent);
        if (record == null) {
            return null;
        }
        return record.getBinder(intent);
    }

    public void stopService(ComponentName componentName) {
    }

    private ServiceRecord findRecord(Intent intent) {
        return service.get(new Intent.FilterComparison(intent));
    }

    private Service getOrCreateService(Intent intent, ServiceInfo serviceInfo) {
        ServiceRecord record = findRecord(intent);
        if (record != null && record.getService() != null) {
            return record.getService();
        }
        Service service = BClient.getClient().createService(serviceInfo);
        record = new ServiceRecord();
        record.setService(service);
        this.service.put(new Intent.FilterComparison(intent), record);
        return service;
    }

    private interface ServiceAction {
        void apply(Service service);
    }
}
