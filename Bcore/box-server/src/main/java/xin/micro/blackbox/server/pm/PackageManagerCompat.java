package xin.micro.blackbox.server.pm;

import android.annotation.SuppressLint;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.ComponentInfo;
import android.content.pm.ConfigurationInfo;
import android.content.pm.FeatureInfo;
import android.content.pm.InstrumentationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.PermissionInfo;
import android.content.pm.ProviderInfo;
import android.content.pm.ServiceInfo;
import android.content.pm.Signature;
import android.os.Build;
import android.os.Process;

import java.io.File;
import java.lang.reflect.Field;
import java.util.Collections;
import java.util.Map;
import java.util.WeakHashMap;

import mirror.android.content.pm.ApplicationInfoL;
import mirror.android.content.pm.ApplicationInfoN;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.ArrayUtils;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.SystemLibraryCompat;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;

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

    private static final String TAG = "PackageManagerCompat";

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
            pi = ServiceCore.getPackageManager().getPackageInfo(ProcessCore.getInstance().getHostPackageName(), PackageManager.PackageInfoFlags.of(flags));
        } catch (PackageManager.NameNotFoundException e) {
            e.printStackTrace();
        }
        if (pi == null) {
            return null;
        }
        // The host PackageInfo is only used as a template; its Bundle fields (metaData and, on
        // Android 9+, SigningInfo) belong to the HOST app and must not leak into the virtual
        // package's reply. metaData is a hidden field, so it has to be cleared reflectively.
        // This is defensive: the observed 3.6MB overflow came from the per-component
        // ApplicationInfo copies, which are now shared and squashed instead of dropped.
        clearReflectiveField(pi, "metaData");
        clearReflectiveField(pi, "signingInfo");
        // The certificate fields of the template are the HOST's. Drop them unless (and until)
        // the caller actually asked for the guest's certificates below, otherwise a plain
        // getPackageInfo() would hand every virtual app the host signature and break integrity
        // checks such as Tinker/RFix's.
        clearReflectiveField(pi, "signatures");
        pi.packageName = p.packageName;
        pi.versionCode = p.versionCode;
        pi.versionName = p.versionName;
        pi.sharedUserId = p.sharedUserId;
        pi.sharedUserLabel = p.sharedUserLabel;
        pi.applicationInfo = generateApplicationInfo(p, flags, state, userId);
        if (pi.applicationInfo == null) {
            // PackageInfo#writeToParcel tolerates a null here (it writes a 0 presence flag), but
            // the client restores the component copies from it (BPackageManager), so hand out the
            // same minimal shell the components fall back to instead of leaving nothing.
            Slog.w(TAG, "no ApplicationInfo for " + p.packageName + ", using a minimal one");
            pi.applicationInfo = fallbackApplicationInfo(p);
        }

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
                    // generateActivityInfo() returns null for components that are hidden or not
                    // installed for this user. Leave them out entirely, the way the platform's
                    // PackageParser does, instead of handing the caller an array with holes.
                    ActivityInfo ai = generateActivityInfo(a, flags, state, userId);
                    if (ai != null) {
                        res[num++] = ai;
                    }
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
                    ActivityInfo ai = generateActivityInfo(a, flags, state, userId);
                    if (ai != null) {
                        res[num++] = ai;
                    }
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
                    ServiceInfo si = generateServiceInfo(s, flags, state, userId);
                    if (si != null) {
                        res[num++] = si;
                    }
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
                    // 「所有文件访问」是特例：系统永远不会给访客授予（它按访客包名去查），
                    // 而 MT管理器这类 App 会直接读 requestedPermissionsFlags 判断自己
                    // 有没有 MANAGE_EXTERNAL_STORAGE，读到未授予就把整个文件管理功能禁用。
                    // 虚拟环境里这个能力由宿主统一持有，所以这里直接标成已授予。
                    if (AllFilesAccess.isSupported() && AllFilesAccess.PERMISSION.equals(perm)) {
                        pi.requestedPermissionsFlags[i] |= PackageInfo.REQUESTED_PERMISSION_GRANTED;
                    }
                }
            }
        }
        Signature[] signatures = null;
        if ((flags & PackageManager.GET_SIGNATURES) != 0) {
            signatures = resolveSignatures(p);
            pi.signatures = signatures;
        }
        if (BuildCompat.isPie()) {
            if ((flags & PackageManager.GET_SIGNING_CERTIFICATES) != 0) {
                // Never write through the template returned by the host PackageManager: on API 33+
                // its SigningInfo may be null (NPE) and on older releases this would mutate the
                // host's cached object. Hand out the guest's own SigningInfo instead.
                android.content.pm.SigningInfo signingInfo = resolveSigningInfo(p);
                if (signingInfo != null) {
                    pi.signingInfo = signingInfo;
                }
            }
        }
        return pi;
    }

    /**
     * Returns the guest's current signing certificates, healing packages whose certificates were
     * never persisted (older builds could not run {@code collectCertificates} on some ROMs).
     *
     * <p>A virtual app that queries its own signature would otherwise receive a null array, which
     * makes integrity checks inside the app fail - Tinker/RFix for instance aborts patch loading
     * with "ShareSecurityCheck init public key fail" because it indexes {@code signatures[0]}. The
     * certificates are read once from the base APK and cached back onto the {@link BPackage}.</p>
     */
    private static Signature[] resolveSignatures(BPackage p) {
        Signature[] signatures = p.signingDetails != null ? p.signingDetails.signatures : null;
        if ((signatures == null || signatures.length == 0)
                && p.signatures != null && p.signatures.length > 0) {
            signatures = p.signatures;
        }
        if (signatures == null || signatures.length == 0) {
            signatures = loadSignaturesFromArchive(p);
            if (signatures != null && signatures.length > 0) {
                // Cache so subsequent lookups (and the next save() of the package settings) keep
                // the certificates without re-parsing the APK.
                p.signatures = signatures;
                if (p.signingDetails == null) {
                    p.signingDetails = new BPackage.SigningDetails(signatures);
                } else {
                    p.signingDetails.signatures = signatures;
                }
            }
        }
        return signatures;
    }

    /**
     * Cached {@code android.content.pm.SigningInfo} per virtual package, read from the base APK.
     * Keyed by identity: a re-parsed package is a new {@link BPackage} and drops its stale entry.
     */
    private static final Map<BPackage, android.content.pm.SigningInfo> signingInfoCache =
            Collections.synchronizedMap(new WeakHashMap<BPackage, android.content.pm.SigningInfo>());

    /**
     * Returns the guest's {@code SigningInfo} as built by the platform from the base APK.
     *
     * <p>It is deliberately not re-created here: on Android 14+ the field backing
     * {@code SigningInfo} is the top-level {@code android.content.pm.SigningDetails}, which is
     * unrelated to the legacy {@code PackageParser$SigningDetails} exposed by our compile-time
     * stub, so any hand-built value would be rejected. Reusing the framework's own object keeps
     * the certificate history, rotation and signing scheme knowledge intact.</p>
     */
    private static android.content.pm.SigningInfo resolveSigningInfo(BPackage p) {
        android.content.pm.SigningInfo cached = signingInfoCache.get(p);
        if (cached != null) {
            return cached;
        }
        PackageInfo archiveInfo = loadArchivePackageInfo(p);
        if (archiveInfo != null && archiveInfo.signingInfo != null) {
            signingInfoCache.put(p, archiveInfo.signingInfo);
            return archiveInfo.signingInfo;
        }
        return null;
    }

    /**
     * Reads the certificates straight from the guest base APK. {@code getPackageArchiveInfo} runs
     * the framework APK parser locally (it does not go through the hooked package service), so it
     * observes the real, unmodified signing block of the cloned APK.
     */
    private static Signature[] loadSignaturesFromArchive(BPackage p) {
        PackageInfo archiveInfo = loadArchivePackageInfo(p);
        if (archiveInfo == null) {
            return null;
        }
        Signature[] signatures = archiveInfo.signatures;
        if ((signatures == null || signatures.length == 0)
                && BuildCompat.isPie() && archiveInfo.signingInfo != null) {
            signatures = archiveInfo.signingInfo.getSigningCertificateHistory();
        }
        if (signatures == null || signatures.length == 0) {
            return null;
        }
        return signatures;
    }

    @SuppressWarnings("deprecation")
    private static PackageInfo loadArchivePackageInfo(BPackage p) {
        if (p == null || p.baseCodePath == null) {
            return null;
        }
        try {
            if (!new File(p.baseCodePath).exists()) {
                return null;
            }
            int flags = PackageManager.GET_SIGNATURES;
            if (BuildCompat.isPie()) {
                flags |= PackageManager.GET_SIGNING_CERTIFICATES;
            }
            return ServiceCore.getPackageManager().getPackageArchiveInfo(p.baseCodePath, flags);
        } catch (Throwable e) {
            Slog.w(TAG, "failed to read signatures from " + p.baseCodePath, e);
            return null;
        }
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
     * Makes every component of the reply point at the very same {@link ApplicationInfo}
     * instance as {@link PackageInfo#applicationInfo}, so that the per-component copies can be
     * squashed on the wire.
     *
     * <p>A virtual package can declare thousands of components (WeChat has 2098 activities) and
     * {@link ComponentInfo#writeToParcel} serialises the full {@link ApplicationInfo} for every
     * single one of them. With an ApplicationInfo of ~1.4KB that alone is ~2.9MB, well past the
     * 1MB binder transaction limit, so a plain {@code getPackageInfo(..., GET_ACTIVITIES)} reply
     * dies with "FAILED BINDER TRANSACTION".</p>
     *
     * <p>Older builds tried to solve this by nulling the component copies out, which is what
     * crashed every app that asked for activities: AOSP
     * {@code ComponentInfo.writeToParcel} calls
     * {@code applicationInfo.writeToParcel(dest, flags)} without any null check (verified on
     * android-5.1.1 through android-37.0), so the server threw a NullPointerException while
     * marshalling the reply, binder turned that into an error reply and the client rethrew it as
     * an NPE naming the caller (see the com.netease.androidcrashhandler crash in
     * {@code CUtil.getVersionName}). The field must therefore never be null.</p>
     *
     * <p>Sharing one instance fixes both problems at once: on Android 11+ (API 30, R) the Parcel
     * writes the first occurrence in full and emits a 4-byte back-reference for the rest (see
     * {@code Parcel#maybeWriteSquashed}, which {@code ApplicationInfo#writeToParcel} started
     * calling in R), so the reply shrinks to a single copy; on older releases the reply is simply
     * as large as before this optimisation existed, i.e. exactly what the platform itself does in
     * {@code PackageParser#generateActivityInfo}, which also hands every component a copy of the
     * application's ApplicationInfo. Either way no component is ever left with a null field.</p>
     */
    public static PackageInfo shareComponentApplicationInfo(PackageInfo pi) {
        if (pi == null || pi.applicationInfo == null) {
            return pi;
        }
        shareComponentApplicationInfo(pi.activities, pi.applicationInfo);
        shareComponentApplicationInfo(pi.receivers, pi.applicationInfo);
        shareComponentApplicationInfo(pi.services, pi.applicationInfo);
        shareComponentApplicationInfo(pi.providers, pi.applicationInfo);
        return pi;
    }

    private static void shareComponentApplicationInfo(ComponentInfo[] components,
                                                      ApplicationInfo applicationInfo) {
        if (components == null) {
            return;
        }
        for (ComponentInfo component : components) {
            // Not a null check: a null here would be serialised as such and blow up inside
            // ComponentInfo#writeToParcel on the server side. Overwrite whatever the generator
            // produced.
            if (component != null) {
                component.applicationInfo = applicationInfo;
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
        ai.applicationInfo = generateComponentApplicationInfo(a.owner, flags, state, userId);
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
        si.applicationInfo = generateComponentApplicationInfo(s.owner, flags, state, userId);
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
        pi.applicationInfo = generateComponentApplicationInfo(p.owner, flags, state, userId);
        return pi;
    }

    /**
     * {@link #generateApplicationInfo} for a field that AOSP dereferences unconditionally:
     * {@link ComponentInfo#writeToParcel} writes {@code applicationInfo} without a null check on
     * every release from android-5.1.1 to android-37.0, so handing a component a null makes the
     * reply blow up inside binder and the caller observes a remote NullPointerException instead
     * of a PackageInfo. Never return null here - fall back to a minimal shell instead.
     */
    private static ApplicationInfo generateComponentApplicationInfo(BPackage p, long flags,
                                                                   BPackageUserState state, int userId) {
        ApplicationInfo ai = generateApplicationInfo(p, flags, state, userId);
        if (ai != null) {
            return ai;
        }
        Slog.w(TAG, "generateApplicationInfo() returned null for "
                + (p != null ? p.packageName : null) + ", using a minimal ApplicationInfo");
        return fallbackApplicationInfo(p);
    }

    private static ApplicationInfo fallbackApplicationInfo(BPackage p) {
        ApplicationInfo ai = null;
        if (p != null && p.applicationInfo != null && p.packageName != null
                && p.packageName.equals(p.applicationInfo.packageName)) {
            ai = new ApplicationInfo(p.applicationInfo);
        }
        if (ai == null) {
            ai = new ApplicationInfo();
        }
        if (p != null) {
            ai.packageName = p.packageName;
            ai.sourceDir = p.baseCodePath;
            ai.publicSourceDir = p.baseCodePath;
        }
        // Virtual packages are reported with the host's uid, exactly like the real generator
        // does (it copies baseApplication.uid, the host's ApplicationInfo).
        ai.uid = Process.myUid();
        return ai;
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
        if (p == null) {
            return null;
        }
        if (!checkUseInstalledOrHidden(flags, state, p.applicationInfo)) {
            return null;
        }
        // The host's ApplicationInfo is only a source of two things: the uid that virtual
        // processes run under and the resolved scan directories. If the real PM refuses to hand
        // it out we must not give up on the whole package: fall back to this (host) process's
        // uid and leave the scan dirs alone, so the caller still gets a usable ApplicationInfo
        // instead of a null that later NPEs inside ComponentInfo#writeToParcel.
        ApplicationInfo baseApplication = null;
        try {
            baseApplication = ServiceCore.getPackageManager().getApplicationInfo(
                    ProcessCore.getInstance().getHostPackageName(),
                    PackageManager.ApplicationInfoFlags.of(flags));
        } catch (Throwable e) {
            Slog.w(TAG, "host getApplicationInfo failed, using the process uid", e);
        }
        String sourceDir = p.baseCodePath;
        if (p.applicationInfo == null) {
            // Only reachable for packages whose cached record was lost; getPackageArchiveInfo
            // returns null for a deleted or unreadable apk, so the field it hands out may be
            // null too.
            PackageInfo archive = ServiceCore.getPackageManager().getPackageArchiveInfo(sourceDir, 0);
            p.applicationInfo = archive != null ? archive.applicationInfo : null;
        }
        if (p.applicationInfo == null) {
            Slog.w(TAG, "no ApplicationInfo for " + p.packageName + " (" + sourceDir + ")");
            return null;
        }
        ApplicationInfo ai = new ApplicationInfo(p.applicationInfo);
        // Same trap as in generatePackageInfo(): ApplicationInfo's copy constructor already
        // carries the HOST's metaData Bundle. If the caller did not ask for metadata we must
        // drop it, otherwise every reply inflates by the size of the host manifest metadata
        // and overflows the binder buffer.
        ai.metaData = null;
        if ((flags & PackageManager.GET_META_DATA) != 0) {
            ai.metaData = p.appMetaData;
        }
        ai.dataDir = BEnvironmentX.PrivateRoot.Data.User.getPackageDir(ai.packageName,userId).getAbsolutePath();
        ai.nativeLibraryDir = BEnvironmentX.PrivateRoot.Data.App.Lib.getDir(ai.packageName).getAbsolutePath();
        ai.processName = BPackageManagerService.fixProcessName(p.packageName, ai.packageName);
        ai.publicSourceDir = sourceDir;
        ai.sourceDir = sourceDir;
//        ai.uid = p.extras.appId;
        // Virtual packages run as the host, so their uid is the host's uid.
        ai.uid = baseApplication != null ? baseApplication.uid : Process.myUid();
        // App Bundle 安装的应用，一部分资源和代码在 split APK 里。只给 base.apk 会让访客
        // 进程的资源表缺条目（Resources$NotFoundException: Unable to find resource ID）。
        // uid 等于宿主 uid，所以 LoadedApk 会直接用 splitSourceDirs 作为 split 资源路径。
        SplitApkCompat.applyTo(ai, SplitApkCompat.resolve(p, sourceDir));

        if (BuildCompat.isL()) {
            ApplicationInfoL.primaryCpuAbi.set(ai, Build.CPU_ABI);
            if (baseApplication != null) {
                ApplicationInfoL.scanPublicSourceDir.set(ai, ApplicationInfoL.scanPublicSourceDir.get(baseApplication));
                ApplicationInfoL.scanSourceDir.set(ai, ApplicationInfoL.scanSourceDir.get(baseApplication));
            }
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
        // A package whose cached ApplicationInfo was lost still has to be reported: returning
        // false here would turn every query into a null reply, and the caller (binder) would
        // rather see a minimal shell than a missing package.
        if (appInfo != null && ClientSystemEnv.isBlackPackage(appInfo.packageName))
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
