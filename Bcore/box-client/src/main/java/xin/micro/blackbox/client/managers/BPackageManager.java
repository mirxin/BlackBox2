package xin.micro.blackbox.client.managers;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.ComponentInfo;
import android.content.pm.PackageInfo;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.os.DeadObjectException;
import android.os.IBinder;
import android.os.RemoteException;

import java.util.Collections;
import java.util.List;

import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.entity.pm.InstalledPackage;
import xin.micro.blackbox.server.pm.IBPackageManagerService;
import xin.micro.blackbox.share.ServicesNames;
import xin.micro.blackbox.share.process.ProcessCore;

/**
 * Created by Milk on 4/14/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class BPackageManager {
    private static BPackageManager sPackageManager = new BPackageManager();
    private IBPackageManagerService mService;

    public static BPackageManager get() {
        return sPackageManager;
    }

    public Intent getLaunchIntentForPackage(String packageName, int userId) {
        // 1. 创建初始Intent：查找带有"应用信息"类别的Activity
        Intent intentToResolve = new Intent(Intent.ACTION_MAIN);
        intentToResolve.addCategory(Intent.CATEGORY_INFO); // 应用信息页面
        intentToResolve.setPackage(packageName); // 指定包名

        // 2. 查询匹配的Activity列表
        List<ResolveInfo> ris = this.queryIntentActivities(intentToResolve,
                0,
                intentToResolve.resolveTypeIfNeeded(ProcessCore.getInstance().getContext().getContentResolver()),
                userId);

        // 3. 如果没有找到CATEGORY_INFO的Activity，则查找LAUNCHER (桌面图标)
        if (ris == null || ris.size() <= 0) {
            // 重用同一个Intent实例
            intentToResolve.removeCategory(Intent.CATEGORY_INFO);
            intentToResolve.addCategory(Intent.CATEGORY_LAUNCHER); // 桌面图标
            intentToResolve.setPackage(packageName);

            ris = this.queryIntentActivities(intentToResolve,
                    0,
                    intentToResolve.resolveTypeIfNeeded(ProcessCore.getInstance().getContext().getContentResolver()),
                    userId);
        }

        // 4. 如果仍然没有找到，返回null
        if (ris == null || ris.size() <= 0) {
            return null;
        }

        // 5. 构建最终的启动Intent
        Intent intent = new Intent(intentToResolve);
        intent.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK); // 在新任务栈中启动
        intent.setClassName(ris.get(0).activityInfo.packageName,
                ris.get(0).activityInfo.name); // 设置具体的Activity类名

        return intent;
    }

    public ResolveInfo resolveService(Intent intent, long flags, String resolvedType, int userId) {
        try {
            return getService().resolveService(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ResolveInfo resolveActivity(Intent intent, long flags, String resolvedType, int userId) {
        try {
            return getService().resolveActivity(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ProviderInfo resolveContentProvider(String authority, long flags, int userId) {
        try {
            return getService().resolveContentProvider(authority, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ResolveInfo resolveIntent(Intent intent, String resolvedType, long flags, int userId) {
        try {
            return getService().resolveIntent(intent, resolvedType, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ApplicationInfo getApplicationInfo(String packageName, long flags, int userId) {
        try {
            return getService().getApplicationInfo(packageName, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public PackageInfo getPackageInfo(String packageName, long flags, int userId) {
        try {
            return restoreComponentApplicationInfo(getService().getPackageInfo(packageName, flags, userId));
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    /**
     * Safety net for replies that still carry a component without {@code applicationInfo}.
     *
     * <p>The server (BPackageManagerService#getPackageInfo) now points every component at the
     * same instance as {@code PackageInfo.applicationInfo}, which both keeps the reply small
     * (Parcel squashes the repeats on API 30+) and keeps the field non-null: AOSP
     * {@code ComponentInfo.writeToParcel} dereferences it without a null check. Older servers
     * nulled the field out instead, so a virtual process talking to one would see nulls here.
     * Fill those in from the enclosing ApplicationInfo - never hand out a null, and reuse the one
     * instance rather than cloning it per component (a package can have thousands of
     * components).</p>
     */
    private static PackageInfo restoreComponentApplicationInfo(PackageInfo packageInfo) {
        if (packageInfo == null) {
            return null;
        }
        if (packageInfo.applicationInfo == null) {
            // A reply produced before the server started sharing its ApplicationInfo may have
            // dropped both the top-level copy and the component ones; nothing to restore from then.
            packageInfo.applicationInfo = findComponentApplicationInfo(packageInfo);
            if (packageInfo.applicationInfo == null) {
                return packageInfo;
            }
        }
        restoreComponentApplicationInfo(packageInfo.activities, packageInfo.applicationInfo);
        restoreComponentApplicationInfo(packageInfo.receivers, packageInfo.applicationInfo);
        restoreComponentApplicationInfo(packageInfo.services, packageInfo.applicationInfo);
        restoreComponentApplicationInfo(packageInfo.providers, packageInfo.applicationInfo);
        return packageInfo;
    }

    private static ApplicationInfo findComponentApplicationInfo(PackageInfo packageInfo) {
        ComponentInfo[][] groups = {
                packageInfo.activities, packageInfo.receivers,
                packageInfo.services, packageInfo.providers};
        for (ComponentInfo[] group : groups) {
            if (group == null) {
                continue;
            }
            for (ComponentInfo component : group) {
                if (component != null && component.applicationInfo != null) {
                    return component.applicationInfo;
                }
            }
        }
        return null;
    }

    private static void restoreComponentApplicationInfo(ComponentInfo[] components,
                                                        ApplicationInfo applicationInfo) {
        if (components == null) {
            return;
        }
        for (ComponentInfo component : components) {
            if (component != null && component.applicationInfo == null) {
                component.applicationInfo = applicationInfo;
            }
        }
    }

    public ServiceInfo getServiceInfo(ComponentName component, long flags, int userId) {
        try {
            return getService().getServiceInfo(component, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ActivityInfo getReceiverInfo(ComponentName componentName, long flags, int userId) {
        try {
            return getService().getReceiverInfo(componentName, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ActivityInfo getActivityInfo(ComponentName component, long flags, int userId) {
        try {
            return getService().getActivityInfo(component, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ProviderInfo getProviderInfo(ComponentName component, long flags, int userId) {
        try {
            return getService().getProviderInfo(component, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public List<ResolveInfo> queryIntentActivities(Intent intent, long flags, String resolvedType, int userId) {
        try {
            return getService().queryIntentActivities(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public List<ResolveInfo> queryBroadcastReceivers(Intent intent, long flags, String resolvedType, int userId) {
        try {
            return getService().queryBroadcastReceivers(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public List<ProviderInfo> queryContentProviders(String processName, int uid, long flags, int userId) {
        try {
            return getService().queryContentProviders(processName, uid, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public InstallResult installPackageAsUser(String file, InstallOption option, int userId) {
        try {
            return getService().installPackageAsUser(file, option, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public List<ApplicationInfo> getInstalledApplications(long flags, int userId) {
        try {
            return getService().getInstalledApplications(flags, userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return Collections.emptyList();
    }

    public List<PackageInfo> getInstalledPackages(long flags, int userId) {
        try {
            return restoreInstalledPackages(getService().getInstalledPackages(flags, userId));
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return Collections.emptyList();
    }

    private static List<PackageInfo> restoreInstalledPackages(List<PackageInfo> packageInfos) {
        if (packageInfos == null) {
            return Collections.emptyList();
        }
        for (PackageInfo packageInfo : packageInfos) {
            restoreComponentApplicationInfo(packageInfo);
        }
        return packageInfos;
    }

    public void uninstallPackageAsUser(String packageName, int userId) {
        try {
            getService().uninstallPackageAsUser(packageName, userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
    }

    public void uninstallPackage(String packageName) {
        try {
            getService().uninstallPackage(packageName);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
    }

    public boolean isInstalled(String packageName, int userId) {
        try {
            return getService().isInstalled(packageName, userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return false;
    }

    public List<InstalledPackage> getInstalledPackagesAsUser(int userId) {
        try {
            return getService().getInstalledPackagesAsUser(userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return Collections.emptyList();
    }

    // ==================== int flags methods (for Android 12 and below)
    // ====================

    public ResolveInfo resolveService(Intent intent, int flags, String resolvedType, int userId) {
        IBPackageManagerService service = getService();
        if (service == null) {
            return null;
        }
        try {
            return service.resolveServiceInt(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
            // 服务端可能刚被冻结/重启：刷新 binder 后再试一次。
            service = getService();
            if (service != null) {
                try {
                    return service.resolveServiceInt(intent, flags, resolvedType, userId);
                } catch (RemoteException retry) {
                    crash(retry);
                }
            }
        }
        return null;
    }

    public ResolveInfo resolveActivity(Intent intent, int flags, String resolvedType, int userId) {
        try {
            return getService().resolveActivityInt(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ProviderInfo resolveContentProvider(String authority, int flags, int userId) {
        try {
            return getService().resolveContentProviderInt(authority, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ResolveInfo resolveIntent(Intent intent, String resolvedType, int flags, int userId) {
        try {
            return getService().resolveIntentInt(intent, resolvedType, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ApplicationInfo getApplicationInfo(String packageName, int flags, int userId) {
        try {
            return getService().getApplicationInfoInt(packageName, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public PackageInfo getPackageInfo(String packageName, int flags, int userId) {
        try {
            return restoreComponentApplicationInfo(getService().getPackageInfoInt(packageName, flags, userId));
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ServiceInfo getServiceInfo(ComponentName component, int flags, int userId) {
        try {
            return getService().getServiceInfoInt(component, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ActivityInfo getReceiverInfo(ComponentName componentName, int flags, int userId) {
        try {
            return getService().getReceiverInfoInt(componentName, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ActivityInfo getActivityInfo(ComponentName component, int flags, int userId) {
        try {
            return getService().getActivityInfoInt(component, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public ProviderInfo getProviderInfo(ComponentName component, int flags, int userId) {
        try {
            return getService().getProviderInfoInt(component, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public List<ApplicationInfo> getInstalledApplications(int flags, int userId) {
        try {
            return getService().getInstalledApplicationsInt(flags, userId);
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return Collections.emptyList();
    }

    public List<PackageInfo> getInstalledPackages(int flags, int userId) {
        try {
            return restoreInstalledPackages(getService().getInstalledPackagesInt(flags, userId));
        } catch (RemoteException e) {
            e.printStackTrace();
        }
        return Collections.emptyList();
    }

    public List<ResolveInfo> queryIntentActivities(Intent intent, int flags, String resolvedType, int userId) {
        try {
            return getService().queryIntentActivitiesInt(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public List<ResolveInfo> queryBroadcastReceivers(Intent intent, int flags, String resolvedType, int userId) {
        try {
            return getService().queryBroadcastReceiversInt(intent, flags, resolvedType, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    public List<ProviderInfo> queryContentProviders(String processName, int uid, int flags, int userId) {
        try {
            return getService().queryContentProvidersInt(processName, uid, flags, userId);
        } catch (RemoteException e) {
            crash(e);
        }
        return null;
    }

    private void crash(Throwable e) {
        // 服务端进程被 Cached Apps Freezer 冻结或重启时，缓存 binder 可能仍然
        // isBinderAlive()==true，必须丢掉它，下一次 getService() 才会重新通过
        // BindProvider 取 binder（并顺带把服务端拉回前台/重启）。
        if (e instanceof DeadObjectException) {
            mService = null;
            ServicesMain.getInstance().invalidate(ServicesNames.PACKAGE_MANAGER);
        }
        e.printStackTrace();
    }

    private IBPackageManagerService getService() {
        if (mService != null && mService.asBinder().isBinderAlive()) {
            return mService;
        }
        IBinder binder = ServicesMain.getInstance().getService(ServicesNames.PACKAGE_MANAGER);
        if (binder == null) {
            return null;
        }
        mService = IBPackageManagerService.Stub.asInterface(binder);
        return mService;
    }
}
