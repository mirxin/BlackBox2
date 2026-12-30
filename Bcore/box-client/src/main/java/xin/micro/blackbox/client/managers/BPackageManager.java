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
package xin.micro.blackbox.client.managers;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.ComponentInfo;
import android.content.pm.PackageInfo;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.os.DeadObjectException;

import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;

import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.entity.pm.InstalledPackage;
import xin.micro.blackbox.server.pm.IBPackageManagerService;
import xin.micro.blackbox.share.ServicesNames;

public class BPackageManager extends BlackManager<IBPackageManagerService> {
    // Split positive/negative isInstalled caches: most answers are false.
    private static final Set<String> installedCache = Collections.newSetFromMap(
            new ConcurrentHashMap<String, Boolean>());
    private static final Set<String> notInstalledCache = Collections.newSetFromMap(
            new ConcurrentHashMap<String, Boolean>());
    private static final BPackageManager packageManager = new BPackageManager();

    public static BPackageManager get() {
        return packageManager;
    }

    @Override
    protected String getServiceName() {
        return ServicesNames.PACKAGE_MANAGER;
    }

    // ComponentInfo.writeToParcel dereferences applicationInfo without a null check.
    private static PackageInfo restoreComponentApplicationInfo(PackageInfo packageInfo) {
        if (packageInfo == null) {
            return null;
        }
        if (packageInfo.applicationInfo == null) {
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

    private static List<PackageInfo> restoreInstalledPackages(List<PackageInfo> packageInfos) {
        if (packageInfos == null) {
            return Collections.emptyList();
        }
        for (PackageInfo packageInfo : packageInfos) {
            restoreComponentApplicationInfo(packageInfo);
        }
        return packageInfos;
    }

    /** Must be called after install/uninstall or a server restart. */
    public static void invalidateInstalledCache() {
        installedCache.clear();
        notInstalledCache.clear();
    }

    public Intent getLaunchIntentForPackage(String packageName, int userId, Context context) {
        Intent intentToResolve = new Intent(Intent.ACTION_MAIN);
        intentToResolve.addCategory(Intent.CATEGORY_INFO);
        intentToResolve.setPackage(packageName);

        List<ResolveInfo> ris = this.queryIntentActivities(intentToResolve,
                0,
                intentToResolve.resolveTypeIfNeeded(context.getContentResolver()),
                userId);

        if (ris == null || ris.size() <= 0) {
            intentToResolve.removeCategory(Intent.CATEGORY_INFO);
            intentToResolve.addCategory(Intent.CATEGORY_LAUNCHER);
            intentToResolve.setPackage(packageName);

            ris = this.queryIntentActivities(intentToResolve,
                    0,
                    intentToResolve.resolveTypeIfNeeded(context.getContentResolver()),
                    userId);
        }

        if (ris == null || ris.size() <= 0) {
            return null;
        }

        Intent intent = new Intent(intentToResolve);
        intent.setFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        intent.setClassName(ris.get(0).activityInfo.packageName,
                ris.get(0).activityInfo.name);

        return intent;
    }

    public ResolveInfo resolveService(Intent intent, long flags, String resolvedType, int userId) {
        return call(s -> s.resolveService(intent, flags, resolvedType, userId), null);
    }

    public ResolveInfo resolveActivity(Intent intent, long flags, String resolvedType, int userId) {
        return call(s -> s.resolveActivity(intent, flags, resolvedType, userId), null);
    }

    public ProviderInfo resolveContentProvider(String authority, long flags, int userId) {
        return call(s -> s.resolveContentProvider(authority, flags, userId), null);
    }

    public ResolveInfo resolveIntent(Intent intent, String resolvedType, long flags, int userId) {
        return call(s -> s.resolveIntent(intent, resolvedType, flags, userId), null);
    }

    public ApplicationInfo getApplicationInfo(String packageName, long flags, int userId) {
        return call(s -> s.getApplicationInfo(packageName, flags, userId), null);
    }

    public PackageInfo getPackageInfo(String packageName, long flags, int userId) {
        return restoreComponentApplicationInfo(call(s -> s.getPackageInfo(packageName, flags, userId), null));
    }

    public ServiceInfo getServiceInfo(ComponentName component, long flags, int userId) {
        return call(s -> s.getServiceInfo(component, flags, userId), null);
    }

    public ActivityInfo getReceiverInfo(ComponentName componentName, long flags, int userId) {
        return call(s -> s.getReceiverInfo(componentName, flags, userId), null);
    }

    public ActivityInfo getActivityInfo(ComponentName component, long flags, int userId) {
        return call(s -> s.getActivityInfo(component, flags, userId), null);
    }

    public ProviderInfo getProviderInfo(ComponentName component, long flags, int userId) {
        return call(s -> s.getProviderInfo(component, flags, userId), null);
    }

    public List<ResolveInfo> queryIntentActivities(Intent intent, long flags, String resolvedType, int userId) {
        return call(s -> s.queryIntentActivities(intent, flags, resolvedType, userId), null);
    }

    public List<ResolveInfo> queryBroadcastReceivers(Intent intent, long flags, String resolvedType, int userId) {
        return call(s -> s.queryBroadcastReceivers(intent, flags, resolvedType, userId), null);
    }

    public List<ResolveInfo> queryIntentServices(Intent intent, long flags, String resolvedType,
                                                 int userId) {
        if (intent == null) {
            return null;
        }
        // AIDL has no resolvedType parameter; fold it into the intent like the server would.
        if (resolvedType != null && intent.getType() == null) {
            intent.setType(resolvedType);
        }
        return call(s -> s.queryIntentServices(intent, flags, userId), null);
    }

    public List<ProviderInfo> queryContentProviders(String processName, int uid, long flags, int userId) {
        return call(s -> s.queryContentProviders(processName, uid, flags, userId), null);
    }

    public InstallResult installPackageAsUser(String file, InstallOption option, int userId) {
        invalidateInstalledCache();
        return call(s -> s.installPackageAsUser(file, option, userId), null);
    }

    public List<ApplicationInfo> getInstalledApplications(long flags, int userId) {
        return call(s -> s.getInstalledApplications(flags, userId), Collections.<ApplicationInfo>emptyList());
    }

    public List<PackageInfo> getInstalledPackages(long flags, int userId) {
        return restoreInstalledPackages(call(s -> s.getInstalledPackages(flags, userId), null));
    }

    public void uninstallPackageAsUser(String packageName, int userId) {
        invalidateInstalledCache();
        run(s -> s.uninstallPackageAsUser(packageName, userId));
    }

    public void uninstallPackage(String packageName) {
        invalidateInstalledCache();
        run(s -> s.uninstallPackage(packageName));
    }

    public boolean isInstalled(String packageName, int userId) {
        if (packageName == null) {
            return false;
        }
        // Hot path: MethodParameterUtils asks once per String argument; cache both outcomes per user.
        String key = packageName + '@' + userId;
        if (installedCache.contains(key)) {
            return true;
        }
        if (notInstalledCache.contains(key)) {
            return false;
        }
        Boolean result = call(s -> s.isInstalled(packageName, userId), null);
        if (result == null) {
            return false;
        }
        if (result) {
            installedCache.add(key);
        } else {
            notInstalledCache.add(key);
        }
        return result;
    }

    public List<InstalledPackage> getInstalledPackagesAsUser(int userId) {
        return call(s -> s.getInstalledPackagesAsUser(userId), Collections.<InstalledPackage>emptyList());
    }

    // int flags methods (Android 12 and below)

    public ResolveInfo resolveService(Intent intent, int flags, String resolvedType, int userId) {
        return callRetry(s -> s.resolveServiceInt(intent, flags, resolvedType, userId), null);
    }

    public ResolveInfo resolveActivity(Intent intent, int flags, String resolvedType, int userId) {
        return call(s -> s.resolveActivityInt(intent, flags, resolvedType, userId), null);
    }

    public ProviderInfo resolveContentProvider(String authority, int flags, int userId) {
        return call(s -> s.resolveContentProviderInt(authority, flags, userId), null);
    }

    public ResolveInfo resolveIntent(Intent intent, String resolvedType, int flags, int userId) {
        return call(s -> s.resolveIntentInt(intent, resolvedType, flags, userId), null);
    }

    public ApplicationInfo getApplicationInfo(String packageName, int flags, int userId) {
        return call(s -> s.getApplicationInfoInt(packageName, flags, userId), null);
    }

    public PackageInfo getPackageInfo(String packageName, int flags, int userId) {
        return restoreComponentApplicationInfo(call(s -> s.getPackageInfoInt(packageName, flags, userId), null));
    }

    public ServiceInfo getServiceInfo(ComponentName component, int flags, int userId) {
        return call(s -> s.getServiceInfoInt(component, flags, userId), null);
    }

    public ActivityInfo getReceiverInfo(ComponentName componentName, int flags, int userId) {
        return call(s -> s.getReceiverInfoInt(componentName, flags, userId), null);
    }

    public ActivityInfo getActivityInfo(ComponentName component, int flags, int userId) {
        return call(s -> s.getActivityInfoInt(component, flags, userId), null);
    }

    public ProviderInfo getProviderInfo(ComponentName component, int flags, int userId) {
        return call(s -> s.getProviderInfoInt(component, flags, userId), null);
    }

    public List<ApplicationInfo> getInstalledApplications(int flags, int userId) {
        return call(s -> s.getInstalledApplicationsInt(flags, userId), Collections.<ApplicationInfo>emptyList());
    }

    public List<PackageInfo> getInstalledPackages(int flags, int userId) {
        return restoreInstalledPackages(call(s -> s.getInstalledPackagesInt(flags, userId), null));
    }

    public List<ResolveInfo> queryIntentActivities(Intent intent, int flags, String resolvedType, int userId) {
        return call(s -> s.queryIntentActivitiesInt(intent, flags, resolvedType, userId), null);
    }

    public List<ResolveInfo> queryBroadcastReceivers(Intent intent, int flags, String resolvedType, int userId) {
        return call(s -> s.queryBroadcastReceiversInt(intent, flags, resolvedType, userId), null);
    }

    public List<ProviderInfo> queryContentProviders(String processName, int uid, int flags, int userId) {
        return call(s -> s.queryContentProvidersInt(processName, uid, flags, userId), null);
    }

    @Override
    protected void onRemoteException(Exception e) {
        // A frozen/restarted server can still report isBinderAlive(); its package table may have changed.
        if (e instanceof DeadObjectException) {
            resetService();
            ServicesMain.getInstance().invalidate(ServicesNames.PACKAGE_MANAGER);
            invalidateInstalledCache();
        }
    }

    @Override
    protected void onServiceResolved(IBPackageManagerService service) {
        invalidateInstalledCache();
    }
}
