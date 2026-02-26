package xin.micro.blackbox;

import android.annotation.SuppressLint;
import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.IBinder;
import android.os.Process;

import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.client.frameworks.BUserManager;
import xin.micro.blackbox.client.hook.AppLifecycleCallback;
import xin.micro.blackbox.client.hook.HookManager;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.share.ServicesNames;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.server.DaemonService;
import xin.micro.blackbox.server.user.BUserHandle;
import xin.micro.blackbox.server.user.BUserInfo;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.ShellUtils;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.BundleCompat;
import xin.micro.blackbox.utils.ProcessUtils;
import xin.micro.blackbox.client.frameworks.BActivityManager;
import xin.micro.blackbox.client.frameworks.BJobManager;
import xin.micro.blackbox.client.frameworks.BPackageManager;
import xin.micro.blackbox.client.ClientMain;
import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.share.process.ProcessCore;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import org.lsposed.hiddenapibypass.HiddenApiBypass;
import mirror.android.app.ActivityThread;
import xin.micro.blackbox.client.frameworks.BStorageManager;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.server.ServiceManager;
import xin.micro.blackbox.client.frameworks.ServicesMain;

import static xin.micro.blackbox.BEnvironment.JUNIT_JAR;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
/**
 * 多进程 - 单例模式
 * 每个线程都会有一个BlackBoxCore
 */
@SuppressLint("StaticFieldLeak")
public class BlackBoxCore{

    public static final String TAG = "BlackBoxCore";
    private static BlackBoxCore instance = new BlackBoxCore();
    private Context context;

    // @Deprecated
    public static BlackBoxCore get() {
        return instance;
    }
    public static BlackBoxCore getInstance() {
        return instance;
    }

    public static PackageManager getPackageManager() {
        return instance.context.getPackageManager();
    }

    public static String getHostPkg() {
        return instance.getHostPackageName();
    }

    public Context getContext() {
        return instance.context;
    }

    public static Object mainThread() {
        return ActivityThread.currentActivityThread.call();
    }

    public static BJobManager getBJobManager() {
        return BJobManager.get();
    }

    public static BPackageManager getBPackageManager() {
        return BPackageManager.get();
    }

    public static BActivityManager getBActivityManager() {
        return BActivityManager.get();
    }

    public static BStorageManager getBStorageManager() {
        return BStorageManager.get();
    }

    private static String getProcessName(Context context) {
        int pid = Process.myPid();
        String processName = null;
        ActivityManager am = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
        for (ActivityManager.RunningAppProcessInfo info : am.getRunningAppProcesses()) {
            if (info.pid == pid) {
                processName = info.processName;
                break;
            }
        }
        if (processName == null) {
            throw new RuntimeException("processName = null");
        }
        return processName;
    }

    private ProcessType mProcessType;

    private Thread.UncaughtExceptionHandler mExceptionHandler;

    // [已停用] AppLifecycleCallback (2026-02-21)
    // 保留字段作为标记，实际功能已迁移到 ProcessCore
    // private AppLifecycleCallback mAppLifecycleCallback = AppLifecycleCallback.EMPTY;

    private BlackBoxCore() {

    }

    /**
     * @deprecated 请使用 ProcessCore.getInstance().getExceptionHandler()
     */
    @Deprecated
    public Thread.UncaughtExceptionHandler getExceptionHandler() {
        return mExceptionHandler;
    }

    /**
     * @deprecated 请使用 ProcessCore.getInstance().setExceptionHandler()
     */
    @Deprecated
    public void setExceptionHandler(Thread.UncaughtExceptionHandler exceptionHandler) {
        mExceptionHandler = exceptionHandler;
        ProcessCore.getInstance().setExceptionHandler(exceptionHandler);
    }

    /**
     * Core: 主初始化
     * 时机：在 Application.onCreate() 之前调用
     * 
     * 顺序：Application构造函数 → attachBaseContext() → onCreate()
     * 
     * 特点：这是 Application 获取 Context 的最早时机
     * 
     * 重要: 实际中这个方法会在 Main Service VirtualApp 创建时多次调用
     * 
     * @param context
     * param clientConfiguration <-已移除
     */
    public void doAttachBaseContext(Context context) {
        // 使用HiddenApiBypass绕过Android 14+的Hidden API限制
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            HiddenApiBypass.addHiddenApiExemptions("");
        }
        this.context = context;
        String processName = getProcessName(this.context);
        ProcessCore.instance.init(context);
        mProcessType = ProcessCore.instance.getProcessType();

        if (this.mProcessType == ProcessType.Main) {
            initJarEnv();
        }

        if (this.mProcessType == ProcessType.BAppClient) {
            // if (processName.endsWith("p0")) {
            // android.os.Debug.waitForDebugger();
            // }
            // android.os.Debug.waitForDebugger();
            HookManager.get().init();
            ClientMain.getInstance().init();
        }
        if (this.mProcessType == ProcessType.Server) {
            android.util.Log.d("MiLog", "[BlackBoxCore] Server process detected, preparing to start DaemonService...");
            Intent intent = new Intent();
            intent.setClass(this.context, DaemonService.class);
            try {
                if (BuildCompat.isOreo()) {
                    android.util.Log.d("MiLog", "[BlackBoxCore] Starting foreground service for DaemonService (Android O+)");
                    this.context.startForegroundService(intent);
                } else {
                    android.util.Log.d("MiLog", "[BlackBoxCore] Starting normal service for DaemonService (pre-O)");
                    this.context.startService(intent);
                }
                android.util.Log.d("MiLog", "[BlackBoxCore] DaemonService start command sent successfully");
            } catch (Exception e) {
                android.util.Log.e("MiLog", "[BlackBoxCore] Failed to start DaemonService", e);
            }
        }
    }

    // Core: 副初始化
    // MainActivity onCreate时调用
    public void doCreate() {
        // fix contentProvider
        if (isVirtualProcess()) {
            ContentProviderDelegate.init();
        }
        if (!isServerProcess()) {
            initService();
        }
    }

    public void startActivity(Intent intent, int userId) {
        getBActivityManager().startActivity(intent, userId);
    }

    public boolean launchApk(String packageName, int userId) {
        Intent launchIntentForPackage = getBPackageManager().getLaunchIntentForPackage(packageName, userId);
        if (launchIntentForPackage == null) {
            return false;
        }
        startActivity(launchIntentForPackage, userId);
        return true;
    }

    public boolean isInstalled(String packageName, int userId) {
        return getBPackageManager().isInstalled(packageName, userId);
    }

    public void uninstallPackageAsUser(String packageName, int userId) {
        getBPackageManager().uninstallPackageAsUser(packageName, userId);
    }

    public void uninstallPackage(String packageName) {
        getBPackageManager().uninstallPackage(packageName);
    }

    public InstallResult installPackageAsUser(String packageName, int userId) {
        try {
            PackageInfo packageInfo = getPackageManager().getPackageInfo(packageName, 0);
            return getBPackageManager().installPackageAsUser(packageInfo.applicationInfo.sourceDir,
                    InstallOption.installBySystem(), userId);
        } catch (PackageManager.NameNotFoundException e) {
            e.printStackTrace();
            return new InstallResult().installError(e.getMessage());
        }
    }

    public InstallResult installPackageAsUser(File apk, int userId) {
        return getBPackageManager().installPackageAsUser(apk.getAbsolutePath(), InstallOption.installByStorage(),
                userId);
    }

    public InstallResult installPackageAsUser(Uri apk, int userId) {
        return getBPackageManager().installPackageAsUser(apk.toString(), InstallOption.installByStorage().makeUriFile(),
                userId);
    }

    public List<ApplicationInfo> getInstalledApplications(int flags, int userId) {
        return getBPackageManager().getInstalledApplications(flags, userId);
    }

    public List<PackageInfo> getInstalledPackages(int flags, int userId) {
        return getBPackageManager().getInstalledPackages(flags, userId);
    }

    public List<BUserInfo> getUsers() {
        return BUserManager.get().getUsers();
    }

    public BUserInfo createUser(int userId) {
        return BUserManager.get().createUser(userId);
    }

    public void deleteUser(int userId) {
        BUserManager.get().deleteUser(userId);
    }

    /**
     * @deprecated AppLifecycleCallback 已停用，保留作为历史标记
     * 请参考 AppLifecycleCallback 类中的说明
     */
    @Deprecated
    public AppLifecycleCallback getAppLifecycleCallback() {
        // return mAppLifecycleCallback;
        return AppLifecycleCallback.EMPTY;
    }

    /**
     * @deprecated AppLifecycleCallback 已停用，保留作为历史标记
     * 请参考 AppLifecycleCallback 类中的说明
     */
    @Deprecated
    public void setAppLifecycleCallback(AppLifecycleCallback appLifecycleCallback) {
        if (appLifecycleCallback == null) {
            throw new IllegalArgumentException("AppLifecycleCallback is null!");
        }
        // mAppLifecycleCallback = appLifecycleCallback;
        // 保留空实现，仅用于兼容旧代码
    }

    public boolean isVirtualProcess() {
        return mProcessType == ProcessType.BAppClient;
    }

    public boolean isMainProcess() {
        return mProcessType == ProcessType.Main;
    }

    public boolean isServerProcess() {
        return mProcessType == ProcessType.Server;
    }

    // ================
    
    public String getHostPackageName() {
        return context.getPackageName();
    }

    private void initService() {
        android.util.Log.d("MiLog", "[BlackBoxCore] initService: starting to fetch all core services");
        
        // 只有在非服务端进程时才需要预获取服务
        xin.micro.blackbox.share.model.ProcessType processType = xin.micro.blackbox.share.process.ProcessCore.instance.getProcessType();
        if (processType != xin.micro.blackbox.share.model.ProcessType.Server) {
            android.util.Log.d("MiLog", "[BlackBoxCore] initService: Non-server process, pre-fetching services");
            
            try {
                ServicesMain.getInstance().getService(ServicesNames.ACTIVITY_MANAGER);
                android.util.Log.d("MiLog", "[BlackBoxCore] initService: ACTIVITY_MANAGER fetched");
            } catch (Exception e) {
                android.util.Log.e("MiLog", "[BlackBoxCore] initService: failed to fetch ACTIVITY_MANAGER", e);
            }
            try {
                ServicesMain.getInstance().getService(ServicesNames.PACKAGE_MANAGER);
                android.util.Log.d("MiLog", "[BlackBoxCore] initService: PACKAGE_MANAGER fetched");
            } catch (Exception e) {
                android.util.Log.e("MiLog", "[BlackBoxCore] initService: failed to fetch PACKAGE_MANAGER", e);
            }
            try {
                ServicesMain.getInstance().getService(ServicesNames.STORAGE_MANAGER);
                android.util.Log.d("MiLog", "[BlackBoxCore] initService: STORAGE_MANAGER fetched");
            } catch (Exception e) {
                android.util.Log.e("MiLog", "[BlackBoxCore] initService: failed to fetch STORAGE_MANAGER", e);
            }
            try {
                ServicesMain.getInstance().getService(ServicesNames.JOB_MANAGER);
                android.util.Log.d("MiLog", "[BlackBoxCore] initService: JOB_MANAGER fetched");
            } catch (Exception e) {
                android.util.Log.e("MiLog", "[BlackBoxCore] initService: failed to fetch JOB_MANAGER", e);
            }
        } else {
            android.util.Log.d("MiLog", "[BlackBoxCore] initService: Server process, skipping service pre-fetch to avoid circular calls");
        }
        
        android.util.Log.d("MiLog", "[BlackBoxCore] initService: completed");
    }

    private void initJarEnv() {
        try {
            InputStream open = context.getAssets().open("junit.jar");
            FileUtils.copyFile(open, JUNIT_JAR);
        } catch (IOException e) {
            e.printStackTrace();
        }
    }
}
