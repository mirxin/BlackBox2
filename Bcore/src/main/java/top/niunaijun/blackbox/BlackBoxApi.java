package top.niunaijun.blackbox;

import android.content.Context;
import android.content.Intent;
import android.os.Process;
import android.net.Uri;

import top.niunaijun.blackbox.entity.pm.InstallResult;
import top.niunaijun.blackbox.client.frameworks.BActivityManager;
import top.niunaijun.blackbox.client.frameworks.BJobManager;
import top.niunaijun.blackbox.client.frameworks.BPackageManager;
import top.niunaijun.blackbox.client.frameworks.BStorageManager;

import java.io.File;

public class BlackBoxApi {
    
    // 获取BlackBox核心实例
    public static BlackBoxCore getBoxCore() {
        return BlackBoxCore.get();
    }
    
    // 获取PackageManager
    public static android.content.pm.PackageManager getPackageManager() {
        return BlackBoxCore.getPackageManager();
    }
    
    // 获取宿主包名
    public static String getHostPkg() {
        return BlackBoxCore.getHostPkg();
    }
    
    // 获取上下文
    public static Context getContext() {
        return BlackBoxCore.getInstance().getContext();
    }
    
    // 获取主线程
    public static Object mainThread() {
        return BlackBoxCore.mainThread();
    }
    
    // 获取Job管理器
    public static BJobManager getBJobManager() {
        return BlackBoxCore.getBJobManager();
    }
    
    // 获取Package管理器
    public static BPackageManager getBPackageManager() {
        return BlackBoxCore.getBPackageManager();
    }
    
    // 获取Activity管理器
    public static BActivityManager getBActivityManager() {
        return BlackBoxCore.getBActivityManager();
    }
    
    // 获取存储管理器
    public static BStorageManager getBStorageManager() {
        return BlackBoxCore.getBStorageManager();
    }
    
    // 启动Activity
    public static void startActivity(Intent intent, int userId) {
        getBoxCore().startActivity(intent, userId);
    }
    
    // 启动应用
    public static boolean launchApk(String packageName, int userId) {
        return getBoxCore().launchApk(packageName, userId);
    }
    
    // 检查是否已安装
    public static boolean isInstalled(String packageName, int userId) {
        return getBoxCore().isInstalled(packageName, userId);
    }
    
    // 卸载应用(指定用户)
    public static void uninstallPackageAsUser(String packageName, int userId) {
        getBoxCore().uninstallPackageAsUser(packageName, userId);
    }
    
    // 卸载应用
    public static void uninstallPackage(String packageName) {
        getBoxCore().uninstallPackage(packageName);
    }
    
    // 安装应用(指定用户)
    public static InstallResult installPackageAsUser(String packageName, int userId) {
        return getBoxCore().installPackageAsUser(packageName, userId);
    }
    
    // 安装应用(通过文件)
    public static InstallResult installPackageAsUser(File apk, int userId) {
        return getBoxCore().installPackageAsUser(apk, userId);
    }
    
    // 安装应用(通过URI)
    public static InstallResult installPackageAsUser(Uri apk, int userId) {
        return getBoxCore().installPackageAsUser(apk, userId);
    }
    
    // 检查是否为虚拟进程
    public static boolean isVirtualProcess() {
        return getBoxCore().isVirtualProcess();
    }
    
    // 检查是否为主进程
    public static boolean isMainProcess() {
        return getBoxCore().isMainProcess();
    }
    
    // 检查是否为服务进程
    public static boolean isServerProcess() {
        return getBoxCore().isServerProcess();
    }
}