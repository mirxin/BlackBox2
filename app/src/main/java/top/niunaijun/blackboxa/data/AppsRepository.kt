package top.niunaijun.blackboxa.data

import android.content.pm.ApplicationInfo
import android.net.Uri
import android.webkit.URLUtil
import androidx.lifecycle.MutableLiveData
import top.niunaijun.blackbox.BlackBoxCore
import top.niunaijun.blackbox.BlackBoxCore.getPackageManager
import top.niunaijun.blackboxa.bean.AppInfo
import top.niunaijun.blackbox.utils.AbiUtils
import java.io.File


/**
 *
 * @Description:
 * @Author: wukaicheng
 * @CreateDate: 2021/4/29 23:05
 * 
 * 列出系统已安装的应用
 * 也负责提供launch API
 */

class AppsRepository {

    @Volatile
    private var mInstalledList = mutableListOf<AppInfo>()

    @Volatile
    private var isLoading = true


    fun previewInstallList(previewingLiveData: MutableLiveData<Boolean>, appsLiveData: MutableLiveData<List<AppInfo>>) {
        isLoading = true

        // 在后台线程中分批加载，避免阻塞 UI
        Thread {
            previewingLiveData.postValue(true)

            val installedApplications: List<ApplicationInfo> = try {
                getPackageManager().getInstalledApplications(android.content.pm.PackageManager.GET_META_DATA)
            } catch (e: Exception) {
                e.printStackTrace()
                getPackageManager().getInstalledApplications(0)
            }

            val installedList = mutableListOf<AppInfo>()

            val batchSize = 20
            var processed = 0

            for (installedApplication in installedApplications) {
                try {
                    val file = File(installedApplication.sourceDir)

                    if ((installedApplication.flags and ApplicationInfo.FLAG_SYSTEM) != 0) continue

                    if (!AbiUtils.isSupport(file)) continue

                    val isXpModule = BlackBoxCore.get().isXposedModule(file)

                    val info = AppInfo(
                            installedApplication.loadLabel(getPackageManager()).toString(),
                            installedApplication.loadIcon(getPackageManager()),
                            installedApplication.packageName,
                            installedApplication.sourceDir,
                            isXpModule
                    )
                    installedList.add(info)
                } catch (e: Exception) {
                    e.printStackTrace()
                }

                processed++
                if (processed % batchSize == 0) {
                    // 每处理一批就发布一次，供 UI 增量显示
                    this.mInstalledList = ArrayList(installedList)
                    appsLiveData.postValue(ArrayList(this.mInstalledList))
                }
            }

            // 发布剩余和完成状态
            this.mInstalledList = installedList
            appsLiveData.postValue(ArrayList(this.mInstalledList))
            isLoading = false
            previewingLiveData.postValue(false)
        }.start()
    }

    fun getInstalledAppList(previewingLiveData: MutableLiveData<Boolean>, appsLiveData: MutableLiveData<List<AppInfo>>) {
        previewingLiveData.postValue(isLoading)
        if (isLoading) {
            // 正在加载中，UI 已通过 previewInstallList 的增量更新获取数据，直接返回即可
            return
        } else {
            previewingLiveData.postValue(isLoading)
            appsLiveData.postValue(ArrayList(mInstalledList))
        }
    }

    fun getInstalledModuleList(previewingLiveData: MutableLiveData<Boolean>, appsLiveData: MutableLiveData<List<AppInfo>>) {
        previewingLiveData.postValue(isLoading)
        if (isLoading) {
            return
        } else {
            previewingLiveData.postValue(isLoading)
            val moduleList = mInstalledList.filter {
                it.isXpModule
            }
            appsLiveData.postValue(moduleList)
        }
    }


    fun getVmInstallList(userId: Int, appsLiveData: MutableLiveData<List<AppInfo>>) {
        // 使用轻量级的 InstalledPackage 列表来避免 Binder IPC 传输大小限制
        val installedPackages = BlackBoxCore.getBPackageManager().getInstalledPackagesAsUser(userId)

        val appInfoList = mutableListOf<AppInfo>()
        installedPackages.forEach { installedPackage ->
            try {
                val applicationInfo = installedPackage.application
                if (applicationInfo != null) {
                    val info = AppInfo(
                            applicationInfo.loadLabel(getPackageManager()).toString(),
                            applicationInfo.loadIcon(getPackageManager()),
                            applicationInfo.packageName,
                            applicationInfo.sourceDir,
                            isInstalledXpModule(applicationInfo.packageName)
                    )
                    appInfoList.add(info)
                }
            } catch (e: Exception) {
                e.printStackTrace()
            }
        }
        appsLiveData.postValue(appInfoList)
    }

    private fun isInstalledXpModule(packageName: String): Boolean {
        val modules = BlackBoxCore.get().installedXPModules
        for (m in modules) {
            if (packageName == m.packageName) {
                return true
            }
        }
        return false
    }

    //
    // Launch Or More API
    //
    fun installApk(source: String, userId: Int, resultLiveData: MutableLiveData<String>) {
        val blackBoxCore = BlackBoxCore.get()
        val installResult = if (URLUtil.isValidUrl(source)) {
            val uri = Uri.parse(source)
            blackBoxCore.installPackageAsUser(uri, userId)
        } else {
            //source == packageName
            blackBoxCore.installPackageAsUser(source, userId)
        }

        if (installResult.success) {
            resultLiveData.postValue("安装成功")
        } else {
            resultLiveData.postValue("安装失败：" + installResult.msg)
        }
        scanUser()
    }

    fun launchApk(packageName: String, userId: Int, launchLiveData: MutableLiveData<Boolean>) {
        val result = BlackBoxCore.get().launchApk(packageName, userId)
        launchLiveData.postValue(result)
    }

    fun unInstall(packageName: String, userID: Int, resultLiveData: MutableLiveData<String>) {
        BlackBoxCore.get().uninstallPackageAsUser(packageName, userID)
        scanUser()
        resultLiveData.postValue("卸载成功")
    }

    private fun scanUser() {
        val blackBoxCore = BlackBoxCore.get()
        val userList = blackBoxCore.users

        if (userList.isEmpty()) {
            return
        }

        val id = userList.last().id

        // 使用轻量级的 getInstalledPackagesAsUser 来避免 Binder IPC 传输大小限制
        if (BlackBoxCore.getBPackageManager().getInstalledPackagesAsUser(id).isEmpty()) {
            blackBoxCore.deleteUser(id)
            scanUser()
        }
    }

}