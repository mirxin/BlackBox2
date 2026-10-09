package xin.micro.blackbox.server.pm;

import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.PackageParser;
import android.os.Parcel;
import android.os.Process;
import android.util.ArrayMap;
import android.util.AtomicFile;

import java.io.File;
import java.io.FileOutputStream;
import java.util.HashMap;
import java.util.Map;

import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.server.BProcessManager;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.compat.PackageParserCompat;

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

    final ArrayMap<String, BPackageSettings> mPackages = new ArrayMap<>();
    private final Map<String, Integer> mAppIds = new HashMap<>();
    private int mCurrUid = 0;

    public Settings() {
        synchronized (mPackages) {
            loadUidLP();
        }
    }

    BPackageSettings getPackageLPw(String name, PackageParser.Package aPackage) {
        BPackageSettings pkgSettings;
        BPackageSettings origSettings = new BPackageSettings();
        origSettings.pkg = new BPackage(aPackage);
        origSettings.pkg.mExtras = origSettings;
        origSettings.pkg.applicationInfo = PackageManagerCompat.generateApplicationInfo(origSettings.pkg, 0,
                BPackageUserState.create(), 0);
        synchronized (mPackages) {
            pkgSettings = mPackages.get(name);
            if (pkgSettings != null) {
                origSettings.appId = pkgSettings.appId;
                origSettings.userState = pkgSettings.userState;
            } else {
                boolean b = registerAppIdLPw(origSettings);
                if (!b) {
                    throw new RuntimeException("registerAppIdLPw err.");
                }
            }
        }
        return origSettings;
    }

    boolean registerAppIdLPw(BPackageSettings p) {
        boolean createdNew = false;
        if (p.appId == 0) {
            // Assign new user ID
            p.appId = acquireAndRegisterNewAppIdLPw(p);
            createdNew = true;
        }
        if (p.appId < 0) {
            createdNew = false;
            // PackageManagerService.reportSettingsProblem(Log.WARN,
            // "Package " + p.name + " could not be assigned a valid UID");
            // throw new PackageManagerException(INSTALL_FAILED_INSUFFICIENT_STORAGE,
            // "Package " + p.name + " could not be assigned a valid UID");
        }
        saveUidLP();
        return createdNew;
    }

    private int acquireAndRegisterNewAppIdLPw(BPackageSettings obj) {
        // Let's be stupidly inefficient for now...
        Integer integer = mAppIds.get(obj.pkg.packageName);
        if (integer != null)
            return integer;

        if (mCurrUid >= Process.LAST_APPLICATION_UID) {
            return -1;
        }
        mCurrUid++;
        mAppIds.put(obj.pkg.packageName, mCurrUid);
        return Process.FIRST_APPLICATION_UID + mCurrUid;
    }

    private void saveUidLP() {
        Parcel parcel = Parcel.obtain();
        FileOutputStream fileOutputStream = null;
        AtomicFile atomicFile = new AtomicFile(BEnvironmentX.PrivateRoot.System.Config.getUidConf());
        try {
            parcel.writeInt(mCurrUid);
            parcel.writeMap(mAppIds);

            fileOutputStream = atomicFile.startWrite();
            FileUtils.writeParcelToOutput(parcel, fileOutputStream);
            atomicFile.finishWrite(fileOutputStream);
        } catch (Exception e) {
            e.printStackTrace();
            atomicFile.failWrite(fileOutputStream);
        } finally {
            parcel.recycle();
        }
    }

    private void loadUidLP() {
        Parcel parcel = Parcel.obtain();
        try {
            byte[] uidBytes = FileUtils.toByteArray(BEnvironmentX.PrivateRoot.System.Config.getUidConf());
            parcel.unmarshall(uidBytes, 0, uidBytes.length);
            parcel.setDataPosition(0);

            mCurrUid = parcel.readInt();
            HashMap hashMap = parcel.readHashMap(HashMap.class.getClassLoader());
            synchronized (mAppIds) {
                mAppIds.clear();
                mAppIds.putAll(hashMap);
            }
        } catch (Exception e) {
            // e.printStackTrace();
        } finally {
            parcel.recycle();
        }
    }

    public void scanPackage() {
        synchronized (mPackages) {
            File appRootDir = BEnvironmentX.PrivateRoot.Data.App.getDir();
            FileUtils.mkdirs(appRootDir);
            File[] apps = appRootDir.listFiles();
            for (File app : apps) {
                if (!app.isDirectory()) {
                    continue;
                }
                updatePackageLP(app);
            }
        }
    }

    private void updatePackageLP(File app) {
        String packageName = app.getName();
        Parcel packageSettingsIn = Parcel.obtain();
        File packageConf = BEnvironmentX.PrivateRoot.System.Config.getPackageConf(packageName);
        try {
            byte[] bPackageSettingsBytes = FileUtils.toByteArray(packageConf);

            packageSettingsIn.unmarshall(bPackageSettingsBytes, 0, bPackageSettingsBytes.length);
            packageSettingsIn.setDataPosition(0);

            BPackageSettings bPackageSettings = new BPackageSettings(packageSettingsIn);
            if (bPackageSettings.installOption.isFlag(InstallOption.FLAG_SYSTEM)) {
                PackageInfo packageInfo = BlackBoxCore.getPackageManager().getPackageInfo(packageName,
                        PackageManager.GET_META_DATA);
                String currPackageSourcePath = packageInfo.applicationInfo.sourceDir;
                boolean hasPackageMetadata = bPackageSettings.pkg != null
                        && bPackageSettings.pkg.baseCodePath != null;
                boolean sourcePathChanged = !hasPackageMetadata
                        || !currPackageSourcePath.equals(bPackageSettings.pkg.baseCodePath);
                // Only (re)parse when the APK location changed (install/update/relocate) or the
                // stored metadata is unusable. Parsing unconditionally on every startup scan made
                // the framework PackageParser emit "Unknown element under <manifest>/<application>/
                // <activity>" warnings for each virtual package, which is pure log noise.
                if (sourcePathChanged) {
                    PackageParser.Package parsedPackage = parsePackage(currPackageSourcePath);
                    if (parsedPackage != null) {
                        if (hasPackageMetadata) {
                            BProcessManager.get().killAllByPackageName(bPackageSettings.pkg.packageName);
                        }
                        BPackage refreshedPackage = new BPackage(parsedPackage);
                        refreshedPackage.baseCodePath = currPackageSourcePath;
                        refreshedPackage.mExtras = bPackageSettings;
                        bPackageSettings.pkg = refreshedPackage;
                        // Refresh path-dependent package files when the APK location changes.
                        BPackageInstallerService.get().updatePackage(bPackageSettings);
                    } else {
                        Slog.e(TAG, "failed to refresh package metadata from " + currPackageSourcePath);
                    }
                }
            }
            bPackageSettings.pkg.mExtras = bPackageSettings;
            bPackageSettings.pkg.applicationInfo = PackageManagerCompat.generateApplicationInfo(bPackageSettings.pkg, 0,
                    BPackageUserState.create(), 0);
            bPackageSettings.save();
            mPackages.put(bPackageSettings.pkg.packageName, bPackageSettings);
            Slog.d(TAG, "loaded Package: " + packageName);
        } catch (Throwable e) {
            e.printStackTrace();
            // bad package
            FileUtils.deleteDir(app);
            mPackages.remove(packageName);
            BProcessManager.get().killAllByPackageName(packageName);
            BPackageManagerService.get().onPackageUninstalled(packageName, true, BUserHandle.USER_ALL);
            Slog.d(TAG, "bad Package: " + packageName);
        } finally {
            packageSettingsIn.recycle();
        }
    }

    private PackageParser.Package parsePackage(String packagePath) {
        try {
            File packageFile = new File(packagePath);
            PackageParser parser = PackageParserCompat.createParser(packageFile);
            return PackageParserCompat.parsePackage(parser, packageFile, 0);
        } catch (Throwable e) {
            Slog.e(TAG, "failed to parse updated package " + packagePath, e);
            return null;
        }
    }
}
