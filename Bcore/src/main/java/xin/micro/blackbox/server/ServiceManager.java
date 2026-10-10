package xin.micro.blackbox.server;

import android.os.IBinder;

import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.server.am.BActivityManagerService;
import xin.micro.blackbox.server.am.BJobManagerService;
import xin.micro.blackbox.server.location.BLocationManagerService;
import xin.micro.blackbox.server.notification.BNotificationManagerService;
import xin.micro.blackbox.server.os.BStorageManagerService;
import xin.micro.blackbox.server.pm.BPackageManagerService;
import xin.micro.blackbox.server.user.BUserManagerService;
import xin.micro.blackbox.share.ServicesNames;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class ServiceManager {
    private static ServiceManager sServiceManager = null;

    private Map<String, IBinder> mCaches = new HashMap<>();

    public static ServiceManager get() {
        if (sServiceManager == null) {
            synchronized (ServiceManager.class) {
                if (sServiceManager == null) {
                    sServiceManager = new ServiceManager();
                }
            }
        }
        return sServiceManager;
    }

    public static IBinder getService(String name) {
        return get().getServiceInternal(name);
    }

    private ServiceManager() {
        mCaches.put(ServicesNames.ACTIVITY_MANAGER, BActivityManagerService.get());
        mCaches.put(ServicesNames.JOB_MANAGER, BJobManagerService.get());
        mCaches.put(ServicesNames.PACKAGE_MANAGER, BPackageManagerService.get());
        mCaches.put(ServicesNames.STORAGE_MANAGER, BStorageManagerService.get());
        mCaches.put(ServicesNames.USER_MANAGER, BUserManagerService.get());
        // mCaches.put(ACCOUNT_MANAGER, BAccountManagerService.get());
        mCaches.put(ServicesNames.LOCATION_MANAGER, BLocationManagerService.get());
        mCaches.put(ServicesNames.NOTIFICATION_MANAGER, BNotificationManagerService.get());



        int pid = android.os.Process.myPid();
    }

    public IBinder getServiceInternal(String name) {
        return mCaches.get(name);
    }
}
