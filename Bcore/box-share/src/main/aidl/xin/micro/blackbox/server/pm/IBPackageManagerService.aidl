// IBPackageManagerService.aidl
package xin.micro.blackbox.server.pm;

// Declare any non-default types here with import statements
import android.content.pm.ApplicationInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.PackageInfo;
import android.content.pm.ServiceInfo;
import android.content.pm.ActivityInfo;
import android.content.pm.ProviderInfo;
import android.content.Intent;
import android.content.ComponentName;

import java.util.List;

import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.InstalledPackage;


interface IBPackageManagerService {
    // long flags methods (for Android 13+)
    ResolveInfo resolveService(in Intent intent, long flags, String resolvedType, int userId);
    ResolveInfo resolveActivity(in Intent intent, long flags, String resolvedType, int userId);
    ProviderInfo resolveContentProvider(String authority, long flag, int userId);
    ResolveInfo resolveIntent(in Intent intent, String resolvedType, long flags, int userId);

    ApplicationInfo getApplicationInfo(String packageName, long flags, int userId);
    PackageInfo getPackageInfo(String packageName, long flags, int userId);
    ServiceInfo getServiceInfo(in ComponentName component, long flags, int userId);
    ActivityInfo getReceiverInfo(in ComponentName componentName, long flags, int userId);
    ActivityInfo getActivityInfo(in ComponentName component, long flags, int userId);
    ProviderInfo getProviderInfo(in ComponentName component, long flags, int userId);
    List<ApplicationInfo> getInstalledApplications(long flags, int userId);
    List<PackageInfo> getInstalledPackages(long flags, int userId);

    List<ResolveInfo> queryIntentActivities(in Intent intent, long flags, String resolvedType, int userId);
    List<ResolveInfo> queryBroadcastReceivers(in Intent intent, long flags, String resolvedType, int userId);
    List<ResolveInfo> queryIntentServices(in Intent intent, long flags, int userId);
    List<ProviderInfo> queryContentProviders(String processName, int uid, long flags, int userId);

    // int flags methods (for Android 12 and below)
    ResolveInfo resolveServiceInt(in Intent intent, int flags, String resolvedType, int userId);
    ResolveInfo resolveActivityInt(in Intent intent, int flags, String resolvedType, int userId);
    ProviderInfo resolveContentProviderInt(String authority, int flag, int userId);
    ResolveInfo resolveIntentInt(in Intent intent, String resolvedType, int flags, int userId);

    ApplicationInfo getApplicationInfoInt(String packageName, int flags, int userId);
    PackageInfo getPackageInfoInt(String packageName, int flags, int userId);
    ServiceInfo getServiceInfoInt(in ComponentName component, int flags, int userId);
    ActivityInfo getReceiverInfoInt(in ComponentName componentName, int flags, int userId);
    ActivityInfo getActivityInfoInt(in ComponentName component, int flags, int userId);
    ProviderInfo getProviderInfoInt(in ComponentName component, int flags, int userId);
    List<ApplicationInfo> getInstalledApplicationsInt(int flags, int userId);
    List<PackageInfo> getInstalledPackagesInt(int flags, int userId);

    List<ResolveInfo> queryIntentActivitiesInt(in Intent intent, int flags, String resolvedType, int userId);
    List<ResolveInfo> queryBroadcastReceiversInt(in Intent intent, int flags, String resolvedType, int userId);
    // List<ResolveInfo> queryIntentServicesInt(in Intent intent, int flags, int userId);
    List<ProviderInfo> queryContentProvidersInt(String processName, int uid, int flags, int userId);

    // Other
    InstallResult installPackageAsUser(String file, in InstallOption option, int userId);
    void uninstallPackageAsUser(String packageName, int userId);
    void uninstallPackage(String packageName);
    void deleteUser(int userId);

    boolean isInstalled(String packageName, int userId);
    List<InstalledPackage> getInstalledPackagesAsUser(int userId);
}
