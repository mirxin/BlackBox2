package xin.micro.blackbox.server.pm;

import android.annotation.SuppressLint;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.ConfigurationInfo;
import android.content.pm.FeatureInfo;
import android.content.pm.InstrumentationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.PackageParser;
import android.content.pm.PermissionInfo;
import android.content.pm.ProviderInfo;
import android.content.pm.ServiceInfo;
import android.os.Build;

import java.lang.reflect.Field;

import mirror.android.content.pm.ApplicationInfoL;
import mirror.android.content.pm.ApplicationInfoN;
import mirror.android.content.pm.SigningInfo;
import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.ArrayUtils;
import xin.micro.blackbox.utils.SystemLibraryCompat;
import xin.micro.blackbox.utils.compat.BuildCompat;

/**
 * Created by Milk on 4/15/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
@SuppressLint("SdCardPath")
public class PackageManagerCompat {

    public static PackageInfo generatePackageInfo(BPackageSettings ps, long flags, BPackageUserState state, int userId) {
        if (ps == null) {
            return null;
        }
        BPackage p = ps.pkg;
        if (p != null) {
            PackageInfo packageInfo = null;
            try {
                packageInfo = generatePackageInfo(p, flags, 0, 0, state, userId);
            } catch (Throwable ignored) {
            }
            return packageInfo;
        }
        return null;
    }

    public static PackageInfo generatePackageInfo(BPackage p, long flags, long firstInstallTime, long lastUpdateTime, BPackageUserState state, int userId) {
        if (!checkUseInstalledOrHidden(flags, state, p.applicationInfo)) {
            return null;
        }

        PackageInfo pi = null;
        try {
            pi = BlackBoxCore.getPackageManager().getPackageInfo(ProcessCore.getInstance().getHostPackageName(), PackageManager.PackageInfoFlags.of(flags));
        } catch (PackageManager.NameNotFoundException e) {
            e.printStackTrace();
        }
        if (pi == null) {
            return null;
        }
        // The host PackageInfo is only used as a template; its Bundle fields (metaData and, on
        // Android 9+, SigningInfo) belong to the HOST app and must not leak into the virtual
        // package's reply. metaData is a hidden field, so it has to be cleared reflectively.
        // This is defensive: the observed 3.6MB overflow was caused by the per-component
        // ApplicationInfo copies removed by stripComponentApplicationInfo(), not by this Bundle.
        clearReflectiveField(pi, "metaData");
        clearReflectiveField(pi, "signingInfo");
        pi.packageName = p.packageName;
        pi.versionCode = p.mVersionCode;
        pi.versionName = p.mVersionName;
        pi.sharedUserId = p.mSharedUserId;
        pi.sharedUserLabel = p.mSharedUserLabel;
        pi.applicationInfo = generateApplicationInfo(p, flags, state, userId);

        pi.firstInstallTime = firstInstallTime;
        pi.lastUpdateTime = lastUpdateTime;
        if (!p.requestedPermissions.isEmpty()) {
            String[] requestedPermissions = new String[p.requestedPermissions.size()];
            p.requestedPermissions.toArray(requestedPermissions);
            pi.requestedPermissions = requestedPermissions;
        }

        if ((flags & PackageManager.GET_GIDS) != 0) {
            pi.gids = new int[]{};
        }
        if ((flags & PackageManager.GET_CONFIGURATIONS) != 0) {
            int N = p.configPreferences != null ? p.configPreferences.size() : 0;
            if (N > 0) {
                pi.configPreferences = new ConfigurationInfo[N];
                p.configPreferences.toArray(pi.configPreferences);
            }
            N = p.reqFeatures != null ? p.reqFeatures.size() : 0;
            if (N > 0) {
                pi.reqFeatures = new FeatureInfo[N];
                p.reqFeatures.toArray(pi.reqFeatures);
            }
        }
        if ((flags & PackageManager.GET_ACTIVITIES) != 0) {
            pi.activities = null;
            final int N = p.activities.size();
            if (N > 0) {
                int num = 0;
                final ActivityInfo[] res = new ActivityInfo[N];
                for (int i = 0; i < N; i++) {
                    final BPackage.Activity a = p.activities.get(i);
                    res[num++] = generateActivityInfo(a, flags, state, userId);
                }
                pi.activities = ArrayUtils.trimToSize(res, num);
            }
        }
        if ((flags & PackageManager.GET_RECEIVERS) != 0) {
            pi.receivers = null;
            final int N = p.receivers.size();
            if (N > 0) {
                int num = 0;
                final ActivityInfo[] res = new ActivityInfo[N];
                for (int i = 0; i < N; i++) {
                    final BPackage.Activity a = p.receivers.get(i);
                    res[num++] = generateActivityInfo(a, flags, state, userId);
                }
                pi.receivers = ArrayUtils.trimToSize(res, num);
            }
        }
        if ((flags & PackageManager.GET_SERVICES) != 0) {
            pi.services = null;
            final int N = p.services.size();
            if (N > 0) {
                int num = 0;
                final ServiceInfo[] res = new ServiceInfo[N];
                for (int i = 0; i < N; i++) {
                    final BPackage.Service s = p.services.get(i);
                    res[num++] = generateServiceInfo(s, flags, state, userId);
                }
                pi.services = ArrayUtils.trimToSize(res, num);
            }
        }
        if ((flags & PackageManager.GET_PROVIDERS) != 0) {
            pi.providers = null;
            final int N = p.providers.size();
            if (N > 0) {
                int num = 0;
                final ProviderInfo[] res = new ProviderInfo[N];
                for (int i = 0; i < N; i++) {
                    final BPackage.Provider pr = p.providers.get(i);
                    ProviderInfo providerInfo = generateProviderInfo(pr, flags, state, userId);
                    if (providerInfo != null) {
                        res[num++] = providerInfo;
                    }
                }
                pi.providers = ArrayUtils.trimToSize(res, num);
            }
        }
        if ((flags & PackageManager.GET_INSTRUMENTATION) != 0) {
            pi.instrumentation = null;
            int N = p.instrumentation.size();
            if (N > 0) {
                pi.instrumentation = new InstrumentationInfo[N];
                for (int i = 0; i < N; i++) {
                    pi.instrumentation[i] = generateInstrumentationInfo(
                            p.instrumentation.get(i), flags);
                }
            }
        }
        if ((flags & PackageManager.GET_PERMISSIONS) != 0) {
            pi.permissions = null;
            int N = p.permissions.size();
            if (N > 0) {
                pi.permissions = new PermissionInfo[N];
                for (int i = 0; i < N; i++) {
                    pi.permissions[i] = generatePermissionInfo(p.permissions.get(i), flags);
                }
            }
            pi.requestedPermissions = null;
            N = p.requestedPermissions.size();
            if (N > 0) {
                pi.requestedPermissions = new String[N];
                pi.requestedPermissionsFlags = new int[N];
                for (int i = 0; i < N; i++) {
                    final String perm = p.requestedPermissions.get(i);
                    pi.requestedPermissions[i] = perm;
                    // The notion of required permissions is deprecated but for compatibility.
//                    pi.requestedPermissionsFlags[i] |= PackageInfo.REQUESTED_PERMISSION_REQUIRED;
//                    if (grantedPermissions != null && grantedPermissions.contains(perm)) {
//                        pi.requestedPermissionsFlags[i] |= PackageInfo.REQUESTED_PERMISSION_GRANTED;
//                    }
                }
            }
        }
        if ((flags & PackageManager.GET_SIGNATURES) != 0) {
            if (BuildCompat.isPie()) {
                pi.signatures = p.mSigningDetails != null ? p.mSigningDetails.signatures : p.mSignatures;
            } else {
                pi.signatures = p.mSignatures;
            }
        }
        if (BuildCompat.isPie()) {
            if ((flags & PackageManager.GET_SIGNING_CERTIFICATES) != 0) {
                // Never write through the template returned by the host PackageManager: on API 33+
                // its SigningInfo may be null (NPE) and on older releases this would mutate the
                // host's cached object. Build a fresh SigningInfo mirror target instead.
                try {
                    PackageParser.SigningDetails signingDetails = PackageParser.SigningDetails.UNKNOWN;
                    signingDetails.signatures = p.mSigningDetails != null ? p.mSigningDetails.signatures : null;
                    android.content.pm.SigningInfo signingInfo = new android.content.pm.SigningInfo();
                    if (SigningInfo.mSigningDetails != null) {
                        SigningInfo.mSigningDetails.set(signingInfo, signingDetails);
                    }
                    pi.signingInfo = signingInfo;
                } catch (Throwable ignored) {
                    // keep signingInfo cleared by clearReflectiveField()
                }
            }
        }
        return pi;
    }

    /**
     * Sets a (possibly hidden) field to {@code null} without hard-coding the field name's
     * availability at compile time. Silently ignored when the field does not exist on the
     * current platform.
     */
    private static void clearReflectiveField(Object target, String fieldName) {
        try {
            Field field = target.getClass().getField(fieldName);
            field.set(target, null);
        } catch (Throwable ignored) {
            // field missing / not accessible - nothing to clear
        }
    }

    /**
     * Removes the per-component {@code applicationInfo} copies from a reply before it crosses
     * binder.
     *
     * <p>A virtual package can declare thousands of components (WeChat has 2098 activities) and
     * {@link android.content.pm.ComponentInfo#writeToParcel} serialises the full
     * {@link ApplicationInfo} for every single one of them. With an ApplicationInfo of ~1.4KB
     * that alone is ~2.9MB, well past the 1MB binder transaction limit, so a plain
     * {@code getPackageInfo(..., GET_ACTIVITIES)} reply dies with
     * "FAILED BINDER TRANSACTION".</p>
     *
     * <p>The component copies are redundant: they are always the application's own
     * ApplicationInfo (see {@link #generateActivityInfo} and friends). The client restores them
     * from {@link PackageInfo#applicationInfo} as soon as the reply arrives
     * (BPackageManager#getPackageInfo), so callers still see non-null
     * ComponentInfo.applicationInfo.</p>
     *
     * <p>Providers are deliberately left untouched: BClient#handleBindApplication installs them
     * straight from the raw binder reply without going through BPackageManager, and
     * ActivityThread#installProvider inspects ProviderInfo.applicationInfo. They are few (tens)
     * and therefore never the cause of the overflow.</p>
     */
    public static PackageInfo stripComponentApplicationInfo(PackageInfo pi) {
        if (pi == null) {
            return null;
        }
        stripComponentApplicationInfo(pi.activities);
        stripComponentApplicationInfo(pi.receivers);
        stripComponentApplicationInfo(pi.services);
        return pi;
    }

    private static void stripComponentApplicationInfo(Object[] components) {
        if (components == null) {
            return;
        }
        for (Object component : components) {
            if (component instanceof android.content.pm.ComponentInfo) {
                ((android.content.pm.ComponentInfo) component).applicationInfo = null;
            }
        }
    }

    public static ActivityInfo generateActivityInfo(BPackage.Activity a, long flags, BPackageUserState state, int userId) {
        if (!checkUseInstalledOrHidden(flags, state, a.info.applicationInfo)) {
            return null;
        }
        // Make shallow copies so we can store the metadata safely
        ActivityInfo ai = new ActivityInfo(a.info);
        ai.metaData = a.metaData;
        ai.processName = BPackageManagerService.fixProcessName(ai.packageName, ai.processName);
        ai.applicationInfo = generateApplicationInfo(a.owner, flags, state, userId);
        return ai;
    }

    public static final ServiceInfo generateServiceInfo(BPackage.Service s, long flags, BPackageUserState state, int userId) {
        if (!checkUseInstalledOrHidden(flags, state, s.info.applicationInfo)) {
            return null;
        }
        // Make shallow copies so we can store the metadata safely
        ServiceInfo si = new ServiceInfo(s.info);
        si.metaData = s.metaData;
        si.processName = BPackageManagerService.fixProcessName(si.packageName, si.processName);
        si.applicationInfo = generateApplicationInfo(s.owner, flags, state, userId);
        return si;
    }

    public static final ProviderInfo generateProviderInfo(BPackage.Provider p, long flags, BPackageUserState state, int userId) {
        if (!checkUseInstalledOrHidden(flags, state, p.info.applicationInfo)) {
            return null;
        }
        // Make shallow copies so we can store the metadata safely
        ProviderInfo pi = new ProviderInfo(p.info);
        if (pi.authority == null)
            return null;
        pi.metaData = p.metaData;
        pi.processName = BPackageManagerService.fixProcessName(pi.packageName, pi.processName);
        if ((flags & PackageManager.GET_URI_PERMISSION_PATTERNS) == 0) {
            pi.uriPermissionPatterns = null;
        }
        pi.applicationInfo = generateApplicationInfo(p.owner, flags, state, userId);
        return pi;
    }

    public static final PermissionInfo generatePermissionInfo(
            BPackage.Permission p, long flags) {
        if (p == null) return null;
        if ((flags & PackageManager.GET_META_DATA) == 0) {
            return p.info;
        }
        PermissionInfo pi = new PermissionInfo(p.info);
        pi.metaData = p.metaData;
        return pi;
    }

    public static final InstrumentationInfo generateInstrumentationInfo(
            BPackage.Instrumentation i, long flags) {
        if (i == null) return null;
        if ((flags & PackageManager.GET_META_DATA) == 0) {
            return i.info;
        }
        InstrumentationInfo ii = new InstrumentationInfo(i.info);
        ii.metaData = i.metaData;
        return ii;
    }

    public static ApplicationInfo generateApplicationInfo(BPackage p, long flags, BPackageUserState state, int userId) {
        if (!checkUseInstalledOrHidden(flags, state, p.applicationInfo)) {
            return null;
        }
        ApplicationInfo baseApplication;
        try {
            baseApplication = BlackBoxCore.getPackageManager().getApplicationInfo(ProcessCore.getInstance().getHostPackageName(), PackageManager.ApplicationInfoFlags.of(flags));
        } catch (Exception e) {
            return null;
        }
        String sourceDir = p.baseCodePath;
        if (p.applicationInfo == null) {
            p.applicationInfo = BlackBoxCore.getPackageManager()
                    .getPackageArchiveInfo(sourceDir, 0).applicationInfo;
        }
        ApplicationInfo ai = new ApplicationInfo(p.applicationInfo);
        // Same trap as in generatePackageInfo(): ApplicationInfo's copy constructor already
        // carries the HOST's metaData Bundle. If the caller did not ask for metadata we must
        // drop it, otherwise every reply inflates by the size of the host manifest metadata
        // and overflows the binder buffer.
        ai.metaData = null;
        if ((flags & PackageManager.GET_META_DATA) != 0) {
            ai.metaData = p.mAppMetaData;
        }
        ai.dataDir = BEnvironmentX.PrivateRoot.Data.User.getPackageDir(ai.packageName,userId).getAbsolutePath();
        ai.nativeLibraryDir = BEnvironmentX.PrivateRoot.Data.App.Lib.getDir(ai.packageName).getAbsolutePath();
        ai.processName = BPackageManagerService.fixProcessName(p.packageName, ai.packageName);
        ai.publicSourceDir = sourceDir;
        ai.sourceDir = sourceDir;
//        ai.uid = p.mExtras.appId;
        ai.uid = baseApplication.uid;

        if (BuildCompat.isL()) {
            ApplicationInfoL.primaryCpuAbi.set(ai, Build.CPU_ABI);
            ApplicationInfoL.scanPublicSourceDir.set(ai, ApplicationInfoL.scanPublicSourceDir.get(baseApplication));
            ApplicationInfoL.scanSourceDir.set(ai, ApplicationInfoL.scanSourceDir.get(baseApplication));
        }
        if (BuildCompat.isN()) {
            ai.deviceProtectedDataDir = BEnvironmentX.PrivateRoot.Data.UserDe.getPackageDir(p.packageName,userId).getAbsolutePath();

            if (ApplicationInfoN.deviceEncryptedDataDir != null) {
                ApplicationInfoN.deviceEncryptedDataDir.set(ai, ai.deviceProtectedDataDir);
            }
            if (ApplicationInfoN.credentialEncryptedDataDir != null) {
                ApplicationInfoN.credentialEncryptedDataDir.set(ai, ai.dataDir);
            }
            if (ApplicationInfoN.deviceProtectedDataDir != null) {
                ApplicationInfoN.deviceProtectedDataDir.set(ai, ai.deviceProtectedDataDir);
            }
            if (ApplicationInfoN.credentialProtectedDataDir != null) {
                ApplicationInfoN.credentialProtectedDataDir.set(ai, ai.dataDir);
            }
        }
        fixJar(ai, p);
        return ai;
    }

    private static boolean checkUseInstalledOrHidden(long flags, BPackageUserState state,
                                                     ApplicationInfo appInfo) {
        if (ClientSystemEnv.isBlackPackage(appInfo.packageName))
            return false;
        // Returns false if the package is hidden system app until installed.
        if (!state.installed || state.hidden) {
            return false;
        }
        return true;
    }

    private static void fixJar(ApplicationInfo info, BPackage p) {
        // 按 vapp 的 manifest 声明 / targetSdk 自动注入其需要的系统库
        // （例如 org.apache.http.legacy），并保证落地文件以 .apk 结尾，
        // 否则 Android 12+ 的 LoadedApk#makePaths 不会把它加进 ClassLoader 的 dex path。
        SystemLibraryCompat.injectSystemLibraries(info,
                p != null ? p.usesLibraries : null,
                p != null ? p.usesOptionalLibraries : null);
    }
}
