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
import xin.micro.blackbox.client.record.service.ServiceRecord;
import xin.micro.blackbox.client.stub.record.StubServiceRecord;
import xin.micro.blackbox.entity.UnbindRecord;


/**
 * Created by Milk on 4/1/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
//原位于client根目录 后迁回stub目录（与 StubService 同包）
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
            e.printStackTrace();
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
            e.printStackTrace();
        }
        return START_NOT_STICKY;
    }

    private void forEachService(ServiceAction action) {
        for (ServiceRecord record : service.values()) {
            Service service = record.getService();
            if (service == null) {
                continue;
            }
            try {
                action.apply(service);
            } catch (Throwable e) {
                e.printStackTrace();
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
            e.printStackTrace();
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
//        if (componentName == null)
//            return;
//        Log.d(TAG, "stopService：" + componentName.toString());
//        ServiceRecord record = findRecord(componentName);
//        if (record == null)
//            return;
//        if (record.getService() != null) {
//            boolean destroy = record.getStartId() > 0;
//            try {
//                if (destroy) {
//                    record.getService().onDestroy();
//                }
//            } catch (Throwable e) {
//                e.printStackTrace();
//            }
//        }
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

    /**
     * 把 Service 生命周期回调广播给当前进程内所有虚拟 Service。
     * 单个虚拟 Service 抛异常不能影响其它 Service，因此逐条 try/catch。
     */
    private interface ServiceAction {
        void apply(Service service);
    }
}
