// IBPackageManagerService.aidl
package top.niunaijun.blackbox.server.pm;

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
import top.niunaijun.blackbox.entity.pm.InstallResult;
import top.niunaijun.blackbox.entity.pm.InstallOption;
import top.niunaijun.blackbox.entity.pm.InstalledPackage;


interface IBPackageManagerService {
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
    List<ProviderInfo> queryContentProviders(String processName, int uid, long flags, int userId);

    InstallResult installPackageAsUser(String file, in InstallOption option, int userId);
    void uninstallPackageAsUser(String packageName, int userId);
    void uninstallPackage(String packageName);
    void deleteUser(int userId);

    boolean isInstalled(String packageName, int userId);
    List<InstalledPackage> getInstalledPackagesAsUser(int userId);
}
