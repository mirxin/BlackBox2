package xin.micro.blackboxa.data;

import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.webkit.URLUtil;

import androidx.lifecycle.MutableLiveData;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

import xin.micro.blackbox.IronCore;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.server.user.BUserInfo;
import xin.micro.blackbox.utils.AbiUtils;
import xin.micro.blackboxa.bean.AppInfo;

public class AppsRepository {
    private volatile List<AppInfo> installedList = new ArrayList<>();
    private volatile boolean isLoading = true;

    public void previewInstallList(MutableLiveData<Boolean> previewingLiveData, MutableLiveData<List<AppInfo>> appsLiveData) {
        isLoading = true;
        Thread thread = new Thread(() -> {
            previewingLiveData.postValue(true);
            List<ApplicationInfo> installedApplications;
            try {
                installedApplications = IronCore.getInstance().getContext().getPackageManager().getInstalledApplications(PackageManager.GET_META_DATA);
            } catch (Exception e) {
                e.printStackTrace();
                installedApplications = IronCore.getInstance().getContext().getPackageManager().getInstalledApplications(0);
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
                            installedApplication.loadLabel(IronCore.getInstance().getContext().getPackageManager()).toString(),
                            installedApplication.loadIcon(IronCore.getInstance().getContext().getPackageManager()),
                            installedApplication.packageName,
                            installedApplication.sourceDir
                    );
                    installedList.add(info);
                } catch (Exception e) {
                    e.printStackTrace();
                }

                processed++;
                if (processed % batchSize == 0) {
                    installedList = new ArrayList<>(installedList);
                    appsLiveData.postValue(new ArrayList<>(installedList));
                }
            }

            installedList = installedList;
            appsLiveData.postValue(new ArrayList<>(installedList));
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
        appsLiveData.postValue(new ArrayList<>(installedList));
    }

    public void getVmInstallList(int userId, MutableLiveData<List<AppInfo>> appsLiveData) {
        List<xin.micro.blackbox.entity.pm.InstalledPackage> installedPackages = IronCore.getInstance().getBPackageManager().getInstalledPackagesAsUser(userId);
        List<AppInfo> appInfoList = new ArrayList<>();
        for (xin.micro.blackbox.entity.pm.InstalledPackage installedPackage : installedPackages) {
            try {
                PackageManager packageManager = IronCore.getInstance().getContext().getPackageManager();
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
        IronCore ironCore = IronCore.getInstance();
        InstallResult installResult;
        if (URLUtil.isValidUrl(source)) {
            Uri uri = Uri.parse(source);
            installResult = ironCore.installPackageAsUser(uri, userId);
        } else {
            installResult = ironCore.installPackageAsUser(source, userId);
        }

        if (installResult.success) {
            resultLiveData.postValue("安装成功");
        } else {
            resultLiveData.postValue("安装失败：" + installResult.msg);
        }
        scanUser();
    }

    public void launchApk(String packageName, int userId, MutableLiveData<Boolean> launchLiveData) {
        boolean result = IronCore.getInstance().launchApk(packageName, userId);
        launchLiveData.postValue(result);
    }

    public void unInstall(String packageName, int userId, MutableLiveData<String> resultLiveData) {
        IronCore.getInstance().uninstallPackageAsUser(packageName, userId);
        scanUser();
        resultLiveData.postValue("卸载成功");
    }

    private void scanUser() {
        IronCore ironCore = IronCore.getInstance();
        List<BUserInfo> userList = ironCore.getUsers();
        if (userList.isEmpty()) {
            return;
        }
        int id = userList.get(userList.size() - 1).id;
        if (ironCore.getBPackageManager().getInstalledPackagesAsUser(id).isEmpty()) {
            ironCore.deleteUser(id);
            scanUser();
        }
    }
}
