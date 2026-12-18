package xin.micro.blackbox.server.pm;

import static android.content.pm.PackageManager.MATCH_DIRECT_BOOT_UNAWARE;

import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.PackageParser;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.os.Binder;
import android.os.RemoteException;
import android.text.TextUtils;

import java.io.File;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Collections;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import java.util.concurrent.CopyOnWriteArrayList;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.entity.pm.BPackage;
import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.entity.pm.InstalledPackage;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.ISystemService;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.server.user.BUserManagerService;
import xin.micro.blackbox.utils.AbiUtils;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.ProcessUtils;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.compat.ObjectsCompat;
import xin.micro.blackbox.utils.compat.PackageParserCompat;

/**
 * Created by Milk on 4/1/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
public class BPackageManagerService extends IBPackageManagerService.Stub implements ISystemService {
    public static final String TAG = "VPackageManagerService";
    private static final BPackageManagerService service = new BPackageManagerService();
    private static final BUserManagerService userManager = BUserManagerService.get();
    final Object installLock = new Object();
    private final Settings settings = new Settings();
    final Map<String, BPackageSettings> packages = settings.packages;
    /**
     * 监听者可能在回调里增删自己（{@code systemReady()} 时 BroadcastManager 注册自己），
     * 普通 ArrayList 在 for-each 中被改会抛 ConcurrentModificationException，
     * 这里改用写时复制容器；同时它会被 Binder 线程并发写入。
     */
    private final List<PackageMonitor> packageMonitors = new CopyOnWriteArrayList<>();
    private final BroadcastReceiver packageChangedHandler = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            String action = intent.getAction();
            if (!TextUtils.isEmpty(action)) {
                if ("android.intent.action.PACKAGE_ADDED".equals(action)
                        || "android.intent.action.PACKAGE_REMOVED".equals(action)) {
                    settings.scanPackage();
                }
            }
        }
    };
    private final ComponentResolver componentResolver;
    private String parserError;

    private BPackageManagerService() {
        componentResolver = new ComponentResolver();
        IntentFilter filter = new IntentFilter();
        filter.addAction("android.intent.action.PACKAGE_ADDED");
        filter.addAction("android.intent.action.PACKAGE_REMOVED");
        filter.addDataScheme("package");
        ServiceCore.getInstance().getContext()
                .registerReceiver(packageChangedHandler, filter);
    }

    public static BPackageManagerService get() {
        return service;
    }

    static String fixProcessName(String defProcessName, String processName) {
        if (processName == null) {
            return defProcessName;
        }
        return processName;
    }

    @Override
    public ApplicationInfo getApplicationInfo(String packageName, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        if (ObjectsCompat.equals(packageName, ServiceCore.getInstance().getHostPackageName())) {
            try {
                return ServiceCore.getPackageManager().getApplicationInfo(packageName,
                        PackageManager.ApplicationInfoFlags.of(flags));
            } catch (PackageManager.NameNotFoundException e) {
                e.printStackTrace();
            }
            return null;
        }
        flags = updateFlags(flags, userId);
        // reader
        synchronized (packages) {
            // Normalize package name to handle renamed packages and static libs
            BPackageSettings ps = packages.get(packageName);
            if (ps != null) {
                BPackage p = ps.pkg;
                return PackageManagerCompat.generateApplicationInfo(p, flags, ps.readUserState(userId), userId);
            }
        }
        return null;
    }

    @Override
    public ResolveInfo resolveService(Intent intent, long flags, String resolvedType, int userId) {
        if (!userManager.exists(userId))
            return null;
        List<ResolveInfo> query = queryIntentServicesInternal(
                intent, resolvedType, flags, userId);
        if (query != null) {
            if (query.size() >= 1) {
                // If there is more than one service with the same priority,
                // just arbitrarily pick the first one.
                return query.get(0);
            }
        }
        return null;
    }

    @Override
    public List<ResolveInfo> queryIntentServices(Intent intent, long flags, int userId) {
        final String resolvedType = intent.resolveTypeIfNeeded(ServiceCore.getInstance().getContext().getContentResolver());
        return this.queryIntentServicesInternal(intent, resolvedType, flags, userId);
    }

    private List<ResolveInfo> queryIntentServicesInternal(Intent intent, String resolvedType, long flags, int userId) {
        ComponentName comp = intent.getComponent();
        if (comp == null) {
            if (intent.getSelector() != null) {
                intent = intent.getSelector();
                comp = intent.getComponent();
            }
        }
        if (comp != null) {
            final List<ResolveInfo> list = new ArrayList<>(1);
            final ServiceInfo si = getServiceInfo(comp, flags, userId);
            if (si != null) {
                // When specifying an explicit component, we prevent the service from being
                // used when either 1) the service is in an instant application and the
                // caller is not the same instant application or 2) the calling package is
                // ephemeral and the activity is not visible to ephemeral applications.
                final ResolveInfo ri = new ResolveInfo();
                ri.serviceInfo = si;
                list.add(ri);
            }
            return list;
        }

        // reader
        synchronized (packages) {
            String pkgName = intent.getPackage();
            if (pkgName == null) {
                return null;
            }
            BPackageSettings bPackageSettings = packages.get(pkgName);
            if (bPackageSettings != null) {
                final BPackage pkg = bPackageSettings.pkg;
                return componentResolver.queryServices(intent, resolvedType, flags, pkg.services,
                        userId);
            }
            return Collections.emptyList();
        }
    }

    @Override
    public ResolveInfo resolveActivity(Intent intent, long flags, String resolvedType, int userId) {
        if (!userManager.exists(userId))
            return null;
        List<ResolveInfo> resolves = queryIntentActivities(intent, resolvedType, flags, userId);
        return chooseBestActivity(intent, resolvedType, flags, resolves);
    }

    @Override
    public ProviderInfo resolveContentProvider(String authority, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        return componentResolver.queryProvider(authority, flags, userId);
    }

    @Override
    public ResolveInfo resolveIntent(Intent intent, String resolvedType, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        List<ResolveInfo> resolves = queryIntentActivities(intent, resolvedType, flags, userId);
        return chooseBestActivity(intent, resolvedType, flags, resolves);
    }

    private ResolveInfo chooseBestActivity(Intent intent, String resolvedType,
                                           long flags, List<ResolveInfo> query) {
        if (query != null) {
            final int N = query.size();
            if (N == 1) {
                return query.get(0);
            } else if (N > 1) {
                // If there is more than one activity with the same priority,
                // then let the user decide between them.
                ResolveInfo r0 = query.get(0);
                ResolveInfo r1 = query.get(1);
                // If the first activity has a higher priority, or a different
                // default, then it is always desirable to pick it.
                if (r0.priority != r1.priority
                        || r0.preferredOrder != r1.preferredOrder
                        || r0.isDefault != r1.isDefault) {
                    return query.get(0);
                }
            }
        }
        return null;
    }

    private List<ResolveInfo> queryIntentActivities(Intent intent,
                                                    String resolvedType, long flags, int userId) {
        final String pkgName = intent.getPackage();
        ComponentName comp = intent.getComponent();
        if (comp == null) {
            if (intent.getSelector() != null) {
                intent = intent.getSelector();
                comp = intent.getComponent();
            }
        }

        if (comp != null) {
            final List<ResolveInfo> list = new ArrayList<>(1);
            final ActivityInfo ai = getActivity(comp, flags, userId);
            if (ai != null) {
                // When specifying an explicit component, we prevent the activity from being
                // used when either 1) the calling package is normal and the activity is within
                // an ephemeral application or 2) the calling package is ephemeral and the
                // activity is not visible to ephemeral applications.
                final ResolveInfo ri = new ResolveInfo();
                ri.activityInfo = ai;
                list.add(ri);
                return list;
            }
        }

        // reader
        synchronized (packages) {
            if (pkgName != null) {
                return componentResolver.queryActivities(intent, resolvedType, flags, userId);
            }
        }
        return Collections.emptyList();
    }

    private ActivityInfo getActivity(ComponentName component, long flags,
                                     int userId) {
        flags = updateFlags(flags, userId);
        synchronized (packages) {
            BPackage.Activity a = componentResolver.getActivity(component);

            if (a != null) {
                BPackageSettings ps = settings.packages.get(component.getPackageName());
                if (ps == null)
                    return null;
                return PackageManagerCompat.generateActivityInfo(a, flags, ps.readUserState(userId), userId);
            }
        }
        return null;
    }

    @Override
    public PackageInfo getPackageInfo(String packageName, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        if (ObjectsCompat.equals(packageName, ServiceCore.getInstance().getHostPackageName())) {
            try {
                return ServiceCore.getPackageManager().getPackageInfo(packageName,
                        PackageManager.PackageInfoFlags.of(flags));
            } catch (PackageManager.NameNotFoundException e) {
                e.printStackTrace();
            }
            return null;
        }

        flags = updateFlags(flags, userId);
        // reader
        synchronized (packages) {
            // Normalize package name to handle renamed packages and static libs
            BPackageSettings ps = packages.get(packageName);
            if (ps != null) {
                PackageInfo pi = PackageManagerCompat.generatePackageInfo(ps, flags, ps.readUserState(userId), userId);
                // A single PackageInfo can carry thousands of components (WeChat: 2098 activities),
                // and every ComponentInfo would serialise its own full ApplicationInfo copy
                // (~1.4KB x 2098 = ~2.9MB), which blows the 1MB binder transaction limit when a
                // caller asks for GET_ACTIVITIES. Point every component at the same instance so
                // Parcel can squash the repeats (API 30+) instead. Never null them out:
                // ComponentInfo#writeToParcel dereferences applicationInfo unconditionally.
                return PackageManagerCompat.shareComponentApplicationInfo(pi);
            }
        }
        return null;
    }

    @Override
    public ServiceInfo getServiceInfo(ComponentName component, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        synchronized (packages) {
            BPackage.Service s = componentResolver.getService(component);
            if (s != null) {
                BPackageSettings ps = packages.get(component.getPackageName());
                if (ps == null)
                    return null;
                return PackageManagerCompat.generateServiceInfo(
                        s, flags, ps.readUserState(userId), userId);
            }
        }
        return null;
    }

    @Override
    public ActivityInfo getReceiverInfo(ComponentName component, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        synchronized (packages) {
            BPackage.Activity a = componentResolver.getReceiver(component);
            if (a != null) {
                BPackageSettings ps = packages.get(component.getPackageName());
                if (ps == null)
                    return null;
                return PackageManagerCompat.generateActivityInfo(
                        a, flags, ps.readUserState(userId), userId);
            }
        }
        return null;
    }

    @Override
    public ActivityInfo getActivityInfo(ComponentName component, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        synchronized (packages) {
            BPackage.Activity a = componentResolver.getActivity(component);

            if (a != null) {
                BPackageSettings ps = packages.get(component.getPackageName());
                if (ps == null)
                    return null;
                return PackageManagerCompat.generateActivityInfo(
                        a, flags, ps.readUserState(userId), userId);
            }
        }
        return null;
    }

    @Override
    public ProviderInfo getProviderInfo(ComponentName component, long flags, int userId) {
        if (!userManager.exists(userId))
            return null;
        synchronized (packages) {
            BPackage.Provider p = componentResolver.getProvider(component);
            if (p != null) {
                BPackageSettings ps = packages.get(component.getPackageName());
                if (ps == null)
                    return null;
                return PackageManagerCompat.generateProviderInfo(
                        p, flags, ps.readUserState(userId), userId);
            }
        }
        return null;
    }

    @Override
    public List<ApplicationInfo> getInstalledApplications(long flags, int userId) {
        return getInstalledApplicationsListInternal(flags, userId, Binder.getCallingUid());
    }

    @Override
    public List<PackageInfo> getInstalledPackages(long flags, int userId) {
        final int callingUid = Binder.getCallingUid();
        // if (getInstantAppPackageName(callingUid) != null) {
        // return ParceledListSlice.emptyList();
        // }
        if (!userManager.exists(userId))
            return Collections.emptyList();

        // writer
        synchronized (packages) {
            ArrayList<PackageInfo> list;
            list = new ArrayList<>(packages.size());
            for (BPackageSettings ps : packages.values()) {
                // if (filterSharedLibPackageLPr(ps, callingUid, userId, flags)) {
                // continue;
                // }
                // if (filterAppAccessLPr(ps, callingUid, userId)) {
                // continue;
                // }
                final PackageInfo pi = getPackageInfo(ps.pkg.packageName, flags, userId);
                if (pi != null) {
                    list.add(pi);
                }
            }
            return new ArrayList<>(list);
        }
    }

    private List<ApplicationInfo> getInstalledApplicationsListInternal(long flags, int userId,
                                                                       int callingUid) {
        if (!userManager.exists(userId))
            return Collections.emptyList();

        // writer
        synchronized (packages) {
            ArrayList<ApplicationInfo> list;
            list = new ArrayList<>(packages.size());
            Collection<BPackageSettings> packageSettings = packages.values();
            for (BPackageSettings ps : packageSettings) {
                // if (filterSharedLibPackageLPr(ps, Binder.getCallingUid(), userId, flags)) {
                // continue;
                // }
                // if (filterAppAccessLPr(ps, callingUid, userId)) {
                // continue;
                // }
                ApplicationInfo ai = PackageManagerCompat.generateApplicationInfo(ps.pkg, flags,
                        ps.readUserState(userId), userId);
                if (ai != null) {
                    list.add(ai);
                }
            }
            return list;
        }
    }

    @Override
    public List<ResolveInfo> queryIntentActivities(Intent intent, long flags, String resolvedType, int userId)
            throws RemoteException {
        if (!userManager.exists(userId))
            return Collections.emptyList();
        final String pkgName = intent.getPackage();
        ComponentName comp = intent.getComponent();
        if (comp == null) {
            if (intent.getSelector() != null) {
                intent = intent.getSelector();
                comp = intent.getComponent();
            }
        }

        if (comp != null) {
            final List<ResolveInfo> list = new ArrayList<>(1);
            final ActivityInfo ai = getActivityInfo(comp, flags, userId);
            if (ai != null) {
                // When specifying an explicit component, we prevent the activity from being
                // used when either 1) the calling package is normal and the activity is within
                // an ephemeral application or 2) the calling package is ephemeral and the
                // activity is not visible to ephemeral applications.
                final ResolveInfo ri = new ResolveInfo();
                ri.activityInfo = ai;
                list.add(ri);
            }
            return list;
        }

        // reader
        List<ResolveInfo> result;
        synchronized (packages) {
            if (pkgName != null) {
                BPackageSettings bPackageSettings = packages.get(pkgName);
                result = null;
                if (bPackageSettings != null) {
                    final BPackage pkg = bPackageSettings.pkg;

                    result = componentResolver.queryActivities(
                            intent, resolvedType, flags, pkg.activities, userId);
                }
                if (result == null || result.size() == 0) {
                    // the caller wants to resolve for a particular package; however, there
                    // were no installed results, so, try to find an ephemeral result
                    if (result == null) {
                        result = new ArrayList<>();
                    }
                }
                return result;
            }
        }
        return Collections.emptyList();
    }

    @Override
    public List<ResolveInfo> queryBroadcastReceivers(Intent intent, long flags, String resolvedType, int userId)
            throws RemoteException {
        if (!userManager.exists(userId))
            return Collections.emptyList();

        ComponentName comp = intent.getComponent();
        if (comp == null) {
            if (intent.getSelector() != null) {
                intent = intent.getSelector();
                comp = intent.getComponent();
            }
        }
        if (comp != null) {
            final List<ResolveInfo> list = new ArrayList<>(1);
            final ActivityInfo ai = getReceiverInfo(comp, flags, userId);
            if (ai != null) {
                // When specifying an explicit component, we prevent the activity from being
                // used when either 1) the calling package is normal and the activity is within
                // an instant application or 2) the calling package is ephemeral and the
                // activity is not visible to instant applications.
                ResolveInfo ri = new ResolveInfo();
                ri.activityInfo = ai;
                list.add(ri);
            }
            return list;
        }

        // reader
        synchronized (packages) {
            String pkgName = intent.getPackage();
            BPackageSettings bPackageSettings = packages.get(pkgName);
            if (bPackageSettings != null) {
                final BPackage pkg = bPackageSettings.pkg;
                return componentResolver.queryReceivers(
                        intent, resolvedType, flags, pkg.receivers, userId);
            }
            return Collections.emptyList();
        }
    }

    @Override
    public List<ProviderInfo> queryContentProviders(String processName, int uid, long flags, int userId)
            throws RemoteException {
        if (!userManager.exists(userId))
            return Collections.emptyList();

        List<ProviderInfo> providers = new ArrayList<>();
        if (TextUtils.isEmpty(processName))
            return providers;
        providers.addAll(componentResolver.queryProviders(processName, null, flags, userId));
        return providers;
    }

    @Override
    public InstallResult installPackageAsUser(String file, InstallOption option, int userId) {
        synchronized (installLock) {
            return installPackageAsUserLocked(file, option, userId);
        }
    }

    @Override
    public void uninstallPackageAsUser(String packageName, int userId) throws RemoteException {
        synchronized (installLock) {
            synchronized (packages) {
                BPackageSettings ps = packages.get(packageName);
                if (ps == null) {
                    return;
                }
                if (!isInstalled(packageName, userId)) {
                    return;
                }
                boolean removeApp = ps.getUserState().size() <= 1;
                BProcessManager.get().killPackageAsUser(packageName, userId);
                int i = BPackageInstallerService.get().uninstallPackageAsUser(ps, removeApp, userId);
                if (i < 0) {
                    // todo
                }

                if (removeApp) {
                    packages.remove(packageName);
                    componentResolver.removeAllComponents(ps.pkg);
                    settings.scanPackage();
                } else {
                    ps.removeUser(userId);
                    ps.save();
                }
                onPackageUninstalled(packageName, removeApp, userId);
            }
        }
    }

    @Override
    public void uninstallPackage(String packageName) {
        synchronized (installLock) {
            synchronized (packages) {
                BPackageSettings ps = packages.get(packageName);
                if (ps == null)
                    return;
                BProcessManager.get().killAllByPackageName(packageName);
                for (Integer userId : ps.getUserIds()) {
                    int i = BPackageInstallerService.get().uninstallPackageAsUser(ps, true, userId);
                    if (i < 0) {
                        continue;
                    }
                    onPackageUninstalled(packageName, true, userId);
                }
                packages.remove(packageName);
                componentResolver.removeAllComponents(ps.pkg);
                settings.scanPackage();
            }
        }
    }

    @Override
    public void deleteUser(int userId) throws RemoteException {
        // 不能一边持 packages 锁一边遍历：uninstallPackageAsUser 内部会拿 installLock、
        // 再拿 packages，并且在"最后一个用户"时把自己从 packages 里删掉，
        // 既会造成 ConcurrentModificationException，也与安装流程构成加锁顺序反转。
        List<String> packageNames;
        synchronized (packages) {
            packageNames = new ArrayList<>(packages.keySet());
        }
        for (String packageName : packageNames) {
            uninstallPackageAsUser(packageName, userId);
        }
    }

    @Override
    public boolean isInstalled(String packageName, int userId) {
        if (!userManager.exists(userId))
            return false;
        synchronized (packages) {
            BPackageSettings ps = packages.get(packageName);
            if (ps == null)
                return false;
            return ps.getInstalled(userId);
        }
    }

    @Override
    public List<InstalledPackage> getInstalledPackagesAsUser(int userId) {
        if (!userManager.exists(userId))
            return Collections.emptyList();
        synchronized (packages) {
            List<InstalledPackage> installedPackages = new ArrayList<>();
            for (BPackageSettings ps : packages.values()) {
                if (ps.getInstalled(userId)) {
                    InstalledPackage installedPackage = new InstalledPackage();
                    installedPackage.userId = userId;
                    installedPackage.packageName = ps.pkg.packageName;
                    installedPackages.add(installedPackage);
                }
            }
            return installedPackages;
        }
    }

    private InstallResult installPackageAsUserLocked(String file, InstallOption option, int userId) {
        InstallResult result = new InstallResult();
        File apkFile = null;
        try {
            if (!userManager.exists(userId)) {
                userManager.createUser(userId);
            }
            if (option.isFlag(InstallOption.FLAG_URI_FILE)) {
                apkFile = new File(BEnvironmentX.PrivateRoot.Cache.getDir(), UUID.randomUUID().toString() + ".apk");
                InputStream inputStream = ServiceCore.getInstance().getContext().getContentResolver()
                        .openInputStream(Uri.parse(file));
                FileUtils.copyFile(inputStream, apkFile);
            } else {
                apkFile = new File(file);
            }

            boolean support = AbiUtils.isSupport(apkFile);
            if (!support) {
                return result.installError(
                        ProcessUtils.is64Bit() ? "not support armeabi-v7a abi" : "not support arm64-v8a abi");
            }

            PackageParser.Package aPackage = parserApk(apkFile.getAbsolutePath());
            if (aPackage == null) {
                String errorMsg = parserError != null ? parserError : "parser apk error.";
                return result.installError(errorMsg);
            }
            result.packageName = aPackage.packageName;

            BPackageSettings bPackageSettings = settings.getPackageLpw(aPackage.packageName, aPackage);
            bPackageSettings.installOption = option;

            // stop pkg
            BProcessManager.get().killPackageAsUser(aPackage.packageName, userId);

            int i = BPackageInstallerService.get().installPackageAsUser(bPackageSettings, userId);
            if (i < 0) {
                return result.installError("install apk error.");
            }
            synchronized (packages) {
                bPackageSettings.setInstalled(true, userId);
                bPackageSettings.save();
            }
            componentResolver.addAllComponents(bPackageSettings.pkg);
            settings.scanPackage();
            onPackageInstalled(bPackageSettings.pkg.packageName, userId);
            return result;
        } catch (Throwable t) {
            t.printStackTrace();
        } finally {
            if (apkFile != null && option.isFlag(InstallOption.FLAG_URI_FILE)) {
                FileUtils.deleteDir(apkFile);
            }
        }
        return result;
    }

    private PackageParser.Package parserApk(String file) {
        parserError = null;
        try {
            File apkFile = new File(file);
            if (!apkFile.exists()) {
                parserError = "APK file not found: " + file;
                Slog.e(TAG, parserError);
                return null;
            }
            if (!apkFile.canRead()) {
                parserError = "Cannot read APK file: " + file;
                Slog.e(TAG, parserError);
                return null;
            }
            PackageParser parser = PackageParserCompat.createParser(apkFile);
            if (parser == null) {
                parserError = "Failed to create PackageParser";
                Slog.e(TAG, parserError);
                return null;
            }
            PackageParser.Package aPackage = PackageParserCompat.parsePackage(parser, apkFile, 0);
            if (aPackage == null) {
                parserError = "Failed to parse APK package";
                Slog.e(TAG, parserError);
                return null;
            }
            PackageParserCompat.collectCertificates(parser, aPackage, 0);
            return aPackage;
        } catch (Throwable t) {
            parserError = "Parse APK error: " + t.getMessage();
            Slog.e(TAG, parserError, t);
            t.printStackTrace();
        }
        return null;
    }

    /**
     * Update given flags based on encryption status of current user.
     */
    private long updateFlags(long flags, int userId) {
        if ((flags & (PackageManager.MATCH_DIRECT_BOOT_UNAWARE
                | PackageManager.MATCH_DIRECT_BOOT_AWARE)) != 0) {
            // Caller expressed an explicit opinion about what encryption
            // aware/unaware components they want to see, so fall through and
            // give them what they want
        } else {
            // Caller expressed no opinion, so match based on user state
            flags |= PackageManager.MATCH_DIRECT_BOOT_AWARE | MATCH_DIRECT_BOOT_UNAWARE;
        }
        return flags;
    }

    public int getAppId(String packageName) {
        BPackageSettings bPackageSettings = packages.get(packageName);
        if (bPackageSettings != null)
            return bPackageSettings.appId;
        return -1;
    }

    Settings getSettings() {
        return settings;
    }

    public void addPackageMonitor(PackageMonitor monitor) {
        if (monitor != null && !packageMonitors.contains(monitor)) {
            packageMonitors.add(monitor);
        }
    }

    public void removePackageMonitor(PackageMonitor monitor) {
        // 这里原来误写成了 add：removePackageMonitor 实际会再注册一次监听者。
        packageMonitors.remove(monitor);
    }

    void onPackageUninstalled(String packageName, boolean removeApp, int userId) {
        for (PackageMonitor packageMonitor : packageMonitors) {
            packageMonitor.onPackageUninstalled(packageName, removeApp, userId);
        }
        Slog.d(TAG, "onPackageUninstalled: " + packageName + ", userId: " + userId);
    }

    void onPackageInstalled(String packageName, int userId) {
        for (PackageMonitor packageMonitor : packageMonitors) {
            packageMonitor.onPackageInstalled(packageName, userId);
        }
        Slog.d(TAG, "onPackageInstalled: " + packageName + ", userId: " + userId);
    }

    @Override
    public void systemReady() {
        settings.scanPackage();
        for (BPackageSettings value : packages.values()) {
            componentResolver.addAllComponents(value.pkg);
        }
    }

    // ==================== int flags methods (for Android 12 and below)
    // ====================

    @Override
    public ResolveInfo resolveServiceInt(Intent intent, int flags, String resolvedType, int userId) {
        return resolveService(intent, (long) flags, resolvedType, userId);
    }

    @Override
    public ResolveInfo resolveActivityInt(Intent intent, int flags, String resolvedType, int userId) {
        return resolveActivity(intent, (long) flags, resolvedType, userId);
    }

    @Override
    public ProviderInfo resolveContentProviderInt(String authority, int flags, int userId) {
        return resolveContentProvider(authority, (long) flags, userId);
    }

    @Override
    public ResolveInfo resolveIntentInt(Intent intent, String resolvedType, int flags, int userId) {
        return resolveIntent(intent, resolvedType, (long) flags, userId);
    }

    @Override
    public ApplicationInfo getApplicationInfoInt(String packageName, int flags, int userId) {
        return getApplicationInfo(packageName, (long) flags, userId);
    }

    @Override
    public PackageInfo getPackageInfoInt(String packageName, int flags, int userId) {
        return getPackageInfo(packageName, (long) flags, userId);
    }

    @Override
    public ServiceInfo getServiceInfoInt(ComponentName component, int flags, int userId) {
        return getServiceInfo(component, (long) flags, userId);
    }

    @Override
    public ActivityInfo getReceiverInfoInt(ComponentName componentName, int flags, int userId) {
        return getReceiverInfo(componentName, (long) flags, userId);
    }

    @Override
    public ActivityInfo getActivityInfoInt(ComponentName component, int flags, int userId) {
        return getActivityInfo(component, (long) flags, userId);
    }

    @Override
    public ProviderInfo getProviderInfoInt(ComponentName component, int flags, int userId) {
        return getProviderInfo(component, (long) flags, userId);
    }

    @Override
    public List<ApplicationInfo> getInstalledApplicationsInt(int flags, int userId) {
        return getInstalledApplications((long) flags, userId);
    }

    @Override
    public List<PackageInfo> getInstalledPackagesInt(int flags, int userId) {
        return getInstalledPackages((long) flags, userId);
    }

    @Override
    public List<ResolveInfo> queryIntentActivitiesInt(Intent intent, int flags, String resolvedType, int userId)
            throws RemoteException {
        return queryIntentActivities(intent, (long) flags, resolvedType, userId);
    }

    @Override
    public List<ResolveInfo> queryBroadcastReceiversInt(Intent intent, int flags, String resolvedType, int userId)
            throws RemoteException {
        return queryBroadcastReceivers(intent, (long) flags, resolvedType, userId);
    }

    @Override
    public List<ProviderInfo> queryContentProvidersInt(String processName, int uid, int flags, int userId)
            throws RemoteException {
        return queryContentProviders(processName, uid, (long) flags, userId);
    }

    public BPackageSettings getBPackageSetting(String packageName) {
        return packages.get(packageName);
    }

    public List<BPackageSettings> getBPackageSettings() {
        return new ArrayList<>(packages.values());
    }
}