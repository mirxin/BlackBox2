package xin.micro.blackbox.server;

import android.os.IBinder;

import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.server.am.BActivityManagerService;
import xin.micro.blackbox.server.am.BJobManagerService;
import xin.micro.blackbox.server.location.BLocationManagerService;
import xin.micro.blackbox.server.notification.BNotificationManagerService;
import xin.micro.blackbox.server.link.BLinkManagerService;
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
public final class ServiceManager {
    private static volatile ServiceManager sServiceManager;

    /**
     * 服务表在构造器里一次性填满，之后只读，因此用不可变视图暴露，避免被意外改写。
     */
    private final Map<String, IBinder> mCaches;

    public static ServiceManager get() {
        ServiceManager manager = sServiceManager;
        if (manager == null) {
            synchronized (ServiceManager.class) {
                manager = sServiceManager;
                if (manager == null) {
                    manager = new ServiceManager();
                    sServiceManager = manager;
                }
            }
        }
        return manager;
    }

    public static IBinder getService(String name) {
        return get().getServiceInternal(name);
    }

    private ServiceManager() {
        Map<String, IBinder> caches = new HashMap<>();
        caches.put(ServicesNames.ACTIVITY_MANAGER, BActivityManagerService.get());
        caches.put(ServicesNames.JOB_MANAGER, BJobManagerService.get());
        caches.put(ServicesNames.PACKAGE_MANAGER, BPackageManagerService.get());
        caches.put(ServicesNames.STORAGE_MANAGER, BStorageManagerService.get());
        caches.put(ServicesNames.USER_MANAGER, BUserManagerService.get());
        caches.put(ServicesNames.LOCATION_MANAGER, BLocationManagerService.get());
        caches.put(ServicesNames.NOTIFICATION_MANAGER, BNotificationManagerService.get());
        // native link 注册表的对外视图：app 主进程靠它查已注册进程、发自杀请求。
        caches.put(ServicesNames.LINK_MANAGER, BLinkManagerService.get());
        mCaches = Collections.unmodifiableMap(caches);
    }

    public IBinder getServiceInternal(String name) {
        return mCaches.get(name);
    }
}
