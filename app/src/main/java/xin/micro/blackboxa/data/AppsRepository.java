package xin.micro.blackboxa.data;

import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.webkit.URLUtil;

import androidx.lifecycle.MutableLiveData;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.BlackBoxCore;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.server.user.BUserInfo;
import xin.micro.blackbox.utils.AbiUtils;
import xin.micro.blackboxa.bean.AppInfo;

public class AppsRepository {
    private volatile List<AppInfo> mInstalledList = new ArrayList<>();
    private volatile boolean isLoading = true;

    public void previewInstallList(MutableLiveData<Boolean> previewingLiveData, MutableLiveData<List<AppInfo>> appsLiveData) {
        isLoading = true;
        Thread thread = new Thread(() -> {
            previewingLiveData.postValue(true);
            List<ApplicationInfo> installedApplications;
            try {
                installedApplications = BlackBoxCore.getPackageManager().getInstalledApplications(PackageManager.GET_META_DATA);
            } catch (Exception e) {
                e.printStackTrace();
                installedApplications = BlackBoxCore.getPackageManager().getInstalledApplications(0);
            }

            List<AppInfo> installedList = new ArrayList<>();
            int batchSize = 20;
            int processed = 0;
            for (ApplicationInfo installedApplication : installedApplications) {
                try {
                    File file = new File(installedApplication.sourceDir);
                    if ((installedApplication.flags & ApplicationInfo.FLAG_SYSTEM) != 0) {
                        continue;
                    }
                    if (!AbiUtils.isSupport(file)) {
                        continue;
                    }
                    AppInfo info = new AppInfo(
                            installedApplication.loadLabel(BlackBoxCore.getPackageManager()).toString(),
                            installedApplication.loadIcon(BlackBoxCore.getPackageManager()),
                            installedApplication.packageName,
                            installedApplication.sourceDir
                    );
                    installedList.add(info);
                } catch (Exception e) {
                    e.printStackTrace();
                }

                processed++;
                if (processed % batchSize == 0) {
                    mInstalledList = new ArrayList<>(installedList);
                    appsLiveData.postValue(new ArrayList<>(mInstalledList));
                }
            }

            mInstalledList = installedList;
            appsLiveData.postValue(new ArrayList<>(mInstalledList));
            isLoading = false;
            previewingLiveData.postValue(false);
        });
        thread.start();
    }

    public void getInstalledAppList(MutableLiveData<Boolean> previewingLiveData, MutableLiveData<List<AppInfo>> appsLiveData) {
        previewingLiveData.postValue(isLoading);
        if (isLoading) {
            return;
        }
        previewingLiveData.postValue(isLoading);
        appsLiveData.postValue(new ArrayList<>(mInstalledList));
    }

    public void getVmInstallList(int userId, MutableLiveData<List<AppInfo>> appsLiveData) {
        List<xin.micro.blackbox.entity.pm.InstalledPackage> installedPackages = BlackBoxCore.getBPackageManager().getInstalledPackagesAsUser(userId);
        List<AppInfo> appInfoList = new ArrayList<>();
        for (xin.micro.blackbox.entity.pm.InstalledPackage installedPackage : installedPackages) {
            try {
                PackageManager packageManager = BlackBoxCore.getPackageManager();
                String packageName = installedPackage.packageName;
                ApplicationInfo applicationInfo = packageManager.getApplicationInfo(packageName, 0);
                AppInfo info = new AppInfo(
                        applicationInfo.loadLabel(packageManager).toString(),
                        applicationInfo.loadIcon(packageManager),
                        packageName,
                        applicationInfo.sourceDir
                );
                appInfoList.add(info);
            } catch (Exception e) {
                e.printStackTrace();
            }
        }
        appsLiveData.postValue(appInfoList);
    }

    public void installApk(String source, int userId, MutableLiveData<String> resultLiveData) {
        BlackBoxCore blackBoxCore = BlackBoxCore.get();
        InstallResult installResult;
        if (URLUtil.isValidUrl(source)) {
            Uri uri = Uri.parse(source);
            installResult = blackBoxCore.installPackageAsUser(uri, userId);
        } else {
            installResult = blackBoxCore.installPackageAsUser(source, userId);
        }

        if (installResult.success) {
            resultLiveData.postValue("安装成功");
        } else {
            resultLiveData.postValue("安装失败：" + installResult.msg);
        }
        scanUser();
    }

    public void launchApk(String packageName, int userId, MutableLiveData<Boolean> launchLiveData) {
        boolean result = BlackBoxCore.get().launchApk(packageName, userId);
        launchLiveData.postValue(result);
    }

    public void unInstall(String packageName, int userId, MutableLiveData<String> resultLiveData) {
        BlackBoxCore.get().uninstallPackageAsUser(packageName, userId);
        scanUser();
        resultLiveData.postValue("卸载成功");
    }

    private void scanUser() {
        BlackBoxCore blackBoxCore = BlackBoxCore.get();
        List<BUserInfo> userList = blackBoxCore.getUsers();
        if (userList.isEmpty()) {
            return;
        }
        int id = userList.get(userList.size() - 1).id;
        if (BlackBoxCore.getBPackageManager().getInstalledPackagesAsUser(id).isEmpty()) {
            blackBoxCore.deleteUser(id);
            scanUser();
        }
    }
}
