package xin.micro.blackbox.server.pm;

import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.PackageParser;
import android.os.Process;
import android.util.ArrayMap;

import java.io.File;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.server.ServiceCore;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.server.ParcelFileUtils;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.compat.PackageParserCompat;

import xin.micro.blackbox.entity.pm.BPackageSettings;
import xin.micro.blackbox.entity.pm.BPackageUserState;
import xin.micro.blackbox.entity.pm.BPackage;

/**
 * Created by Milk on 4/13/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
/* public */ class Settings {
    public static final String TAG = "Settings";

    final ArrayMap<String, BPackageSettings> packages = new ArrayMap<>();
    private final Map<String, Integer> appIds = new HashMap<>();
    private int currUid = 0;

    public Settings() {
        // loadUidLpw() 自己只碰 currUid/appIds，由它内部同步；这里不需要再套 packages 的锁。
        loadUidLpw();
    }

    BPackageSettings getPackageLpw(String name, PackageParser.Package aPackage) {
        BPackageSettings pkgSettings;
        BPackageSettings origSettings = new BPackageSettings();
        origSettings.pkg = new BPackage(aPackage);
        origSettings.pkg.extras = origSettings;
        origSettings.pkg.applicationInfo = PackageManagerCompat.generateApplicationInfo(origSettings.pkg, 0,
                BPackageUserState.create(), 0);
        synchronized (packages) {
            pkgSettings = packages.get(name);
            if (pkgSettings != null) {
                origSettings.appId = pkgSettings.appId;
                origSettings.userState = pkgSettings.userState;
            } else {
                boolean b = registerAppIdLpw(origSettings);
                if (!b) {
                    throw new RuntimeException("registerAppIdLpw err.");
                }
            }
        }
        return origSettings;
    }

    boolean registerAppIdLpw(BPackageSettings p) {
        boolean createdNew = false;
        if (p.appId == 0) {
            // Assign new user ID
            p.appId = acquireAndRegisterNewAppIdLpw(p);
            createdNew = true;
        }
        if (p.appId < 0) {
            createdNew = false;
            // PackageManagerService.reportSettingsProblem(Log.WARN,
            // "Package " + p.name + " could not be assigned a valid UID");
            // throw new PackageManagerException(INSTALL_FAILED_INSUFFICIENT_STORAGE,
            // "Package " + p.name + " could not be assigned a valid UID");
        }
        saveUidLpw();
        return createdNew;
    }

    private int acquireAndRegisterNewAppIdLpw(BPackageSettings obj) {
        // Let's be stupidly inefficient for now...
        Integer integer = appIds.get(obj.pkg.packageName);
        if (integer != null)
            return integer;

        if (currUid >= Process.LAST_APPLICATION_UID) {
            return -1;
        }
        currUid++;
        appIds.put(obj.pkg.packageName, currUid);
        return Process.FIRST_APPLICATION_UID + currUid;
    }

    private void saveUidLpw() {
        ParcelFileUtils.writeAtomically(BEnvironmentX.PrivateRoot.System.Config.getUidConf(), parcel -> {
            parcel.writeInt(currUid);
            parcel.writeMap(appIds);
        });
    }

    private void loadUidLpw() {
        // 读不到或读坏时保持初始状态（currUid == 0、空 appIds），下次 saveUidLpw() 重新生成，
        // 与旧实现里被注释掉的 e.printStackTrace() 行为一致。
        ParcelFileUtils.read(BEnvironmentX.PrivateRoot.System.Config.getUidConf(), parcel -> {
            currUid = parcel.readInt();
            HashMap hashMap = parcel.readHashMap(HashMap.class.getClassLoader());
            synchronized (appIds) {
                appIds.clear();
                if (hashMap != null) {
                    appIds.putAll(hashMap);
                }
            }
        });
    }

    public void scanPackage() {
        synchronized (packages) {
            File appRootDir = BEnvironmentX.PrivateRoot.Data.App.getDir();
            FileUtils.mkdirs(appRootDir);
            File[] apps = appRootDir.listFiles();
            if (apps == null) {
                return;
            }
            for (File app : apps) {
                if (!app.isDirectory()) {
                    continue;
                }
                updatePackageLpw(app);
            }
        }
    }

    private void updatePackageLpw(File app) {
        String packageName = app.getName();
        File packageConf = BEnvironmentX.PrivateRoot.System.Config.getPackageConf(packageName);
        try {
            final BPackageSettings[] holder = new BPackageSettings[1];
            if (!ParcelFileUtils.read(packageConf, parcel -> holder[0] = new BPackageSettings(parcel))
                    || holder[0] == null) {
                // 与旧实现一致：读不到/读坏（含 packageConf 缺失）都当作 bad package 清理。
                throw new IllegalStateException("failed to read " + packageConf);
            }
            BPackageSettings bPackageSettings = holder[0];
            refreshSystemPackageL(packageName, bPackageSettings);
            bPackageSettings.pkg.extras = bPackageSettings;
            bPackageSettings.pkg.applicationInfo = PackageManagerCompat.generateApplicationInfo(bPackageSettings.pkg, 0,
                    BPackageUserState.create(), 0);
            bPackageSettings.save();
            packages.put(bPackageSettings.pkg.packageName, bPackageSettings);

            // Slog.d(TAG, "loaded Package: " + packageName);

        } catch (Throwable e) {
            e.printStackTrace();
            // bad package
            FileUtils.deleteDir(app);
            packages.remove(packageName);
            BProcessManager.get().killAllByPackageName(packageName);
            BPackageManagerService.get().onPackageUninstalled(packageName, true, BUserHandle.USER_ALL);
            Slog.d(TAG, "bad Package: " + packageName);
        }
    }

    /**
     * 系统预装包在每次启动扫描时校验落地路径与签名信息，必要时重新解析 APK 刷新元数据。
     * 拆出来只是为了 {@link #updatePackageLpw(File)} 里"读出配置 → 刷新 → 落库"三段能一眼看清。
     */
    private void refreshSystemPackageL(String packageName, BPackageSettings bPackageSettings) {
        if (!bPackageSettings.installOption.isFlag(InstallOption.FLAG_SYSTEM)) {
            return;
        }
        PackageInfo packageInfo = null;
        try {
            packageInfo = ServiceCore.getPackageManager().getPackageInfo(packageName,
                    PackageManager.GET_META_DATA);
        } catch (Exception e) {
            // 宿主 PackageManager 查不到这个包：可能已被卸载，或者被 ROM 从包列表里藏掉。
            // 旧代码吞掉异常后立刻取 packageInfo.applicationInfo，必然 NPE；那个 NPE 会被
            // updatePackageLpw 的外层 catch 当成“坏包”，把整份安装记录删掉。宁可这次不刷新
            // 元数据，也不能丢用户的安装记录。
            Slog.w(TAG, "refreshSystemPackageL: cannot resolve " + packageName, e);
            return;
        }
        if (packageInfo == null || packageInfo.applicationInfo == null) {
            Slog.w(TAG, "refreshSystemPackageL: no ApplicationInfo for " + packageName);
            return;
        }
        String currPackageSourcePath = packageInfo.applicationInfo.sourceDir;
        boolean hasPackageMetadata = bPackageSettings.pkg != null
                && bPackageSettings.pkg.baseCodePath != null;
        boolean sourcePathChanged = !hasPackageMetadata
                || !currPackageSourcePath.equals(bPackageSettings.pkg.baseCodePath);
        // Older builds persisted packages without their certificates (collectCertificates
        // used to fail on some ROMs). Without them every signature lookup for the virtual
        // app returns a null array, which makes Tinker/RFix abort with
        // "ShareSecurityCheck init public key fail". Re-parse such packages so the
        // signatures are restored and persisted again.
        boolean signaturesMissing = !hasSignatures(bPackageSettings.pkg);
        // Only (re)parse when the APK location changed (install/update/relocate), the
        // stored metadata is unusable or signatures are missing. Parsing unconditionally
        // on every startup scan made the framework PackageParser emit "Unknown element
        // under <manifest>/<application>/<activity>" warnings for each virtual package,
        // which is pure log noise.
        if (!sourcePathChanged && !signaturesMissing) {
            return;
        }
        PackageParser.Package parsedPackage = parsePackage(currPackageSourcePath);
        if (parsedPackage == null) {
            Slog.e(TAG, "failed to refresh package metadata from " + currPackageSourcePath);
            return;
        }
        if (hasPackageMetadata && sourcePathChanged) {
            BProcessManager.get().killAllByPackageName(bPackageSettings.pkg.packageName);
        }
        BPackage refreshedPackage = new BPackage(parsedPackage);
        refreshedPackage.baseCodePath = currPackageSourcePath;
        refreshedPackage.extras = bPackageSettings;
        bPackageSettings.pkg = refreshedPackage;
        // Refresh path-dependent package files when the APK location changes.
        if (sourcePathChanged) {
            BPackageInstallerService.get().updatePackage(bPackageSettings);
        }
    }

    private PackageParser.Package parsePackage(String packagePath) {
        try {
            File packageFile = new File(packagePath);
            PackageParser parser = PackageParserCompat.createParser(packageFile);
            PackageParser.Package parsedPackage = PackageParserCompat.parsePackage(parser, packageFile, 0);
            if (parsedPackage != null) {
                // collectCertificates fills in signingDetails/signatures. It is best effort:
                // a failure must not drop the whole package, signature lookups fall back to
                // reading the APK on demand (PackageManagerCompat#resolveSignatures).
                try {
                    PackageParserCompat.collectCertificates(parser, parsedPackage, 0);
                } catch (Throwable e) {
                    Slog.w(TAG, "failed to collect certificates for " + packagePath, e);
                }
            }
            return parsedPackage;
        } catch (Throwable e) {
            Slog.e(TAG, "failed to parse updated package " + packagePath, e);
            return null;
        }
    }

    private static boolean hasSignatures(BPackage pkg) {
        if (pkg == null) {
            return false;
        }
        if (pkg.signingDetails != null
                && pkg.signingDetails.signatures != null
                && pkg.signingDetails.signatures.length > 0) {
            return true;
        }
        return pkg.signatures != null && pkg.signatures.length > 0;
    }
}
