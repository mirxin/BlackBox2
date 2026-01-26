package top.niunaijun.blackbox;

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

import top.niunaijun.blackbox.client.ClientConfiguration;
import top.niunaijun.blackbox.client.StubManifest;
import top.niunaijun.blackbox.client.frameworks.BUserManager;
import top.niunaijun.blackbox.client.hook.AppLifecycleCallback;
import top.niunaijun.blackbox.client.hook.HookManager;
import top.niunaijun.blackbox.entity.pm.InstallOption;
import top.niunaijun.blackbox.entity.pm.InstallResult;
import top.niunaijun.blackbox.server.DaemonService;
import top.niunaijun.blackbox.server.user.BUserHandle;
import top.niunaijun.blackbox.server.user.BUserInfo;
import top.niunaijun.blackbox.utils.FileUtils;
import top.niunaijun.blackbox.utils.ShellUtils;
import top.niunaijun.blackbox.utils.compat.BuildCompat;
import top.niunaijun.blackbox.utils.compat.BundleCompat;
import top.niunaijun.blackbox.utils.provider.ProviderCall;
import top.niunaijun.blackbox.client.frameworks.BActivityManager;
import top.niunaijun.blackbox.client.frameworks.BJobManager;
import top.niunaijun.blackbox.client.frameworks.BPackageManager;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import org.lsposed.hiddenapibypass.HiddenApiBypass;
import mirror.android.app.ActivityThread;
import top.niunaijun.blackbox.client.frameworks.BStorageManager;
import top.niunaijun.blackbox.client.hook.delegate.ContentProviderDelegate;
import top.niunaijun.blackbox.server.ServiceManager;

import static top.niunaijun.blackbox.BEnvironment.JUNIT_JAR;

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
public class BlackBoxCore extends ClientConfiguration {
    /**
     * Process type
     */
    private enum ProcessType {
        /**
         * Server process / 服务线程(例如通知)
         */
        Server,
        /**
         * Virtual app process / 虚拟应用线程(子线程)
         */
        BAppClient,
        /**
         * Main process / 主线程
         */
        Main,
    }

    public static final String TAG = "BlackBoxCore";
    private static BlackBoxCore instance = new BlackBoxCore();
    private Context sContext;

    // @Deprecated
    public static BlackBoxCore get() {
        return instance;
    }
    public static BlackBoxCore getInstance() {
        return instance;
    }

    public static PackageManager getPackageManager() {
        return instance.sContext.getPackageManager();
    }

    public static String getHostPkg() {
        return instance.getHostPackageName();
    }

    public Context getContext() {
        return instance.sContext;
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

    public static boolean is64Bit() {
        if (BuildCompat.isM()) {
            return Process.is64Bit();
        } else {
            return Build.CPU_ABI.equals("arm64-v8a");
        }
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

    private Map<String, IBinder> mServices = new HashMap<>();

    private Thread.UncaughtExceptionHandler mExceptionHandler;

    private ClientConfiguration mClientConfiguration;

    private AppLifecycleCallback mAppLifecycleCallback = AppLifecycleCallback.EMPTY;

    private BlackBoxCore() {

    }

    public Thread.UncaughtExceptionHandler getExceptionHandler() {
        return mExceptionHandler;
    }

    @Deprecated
    public void setExceptionHandler(Thread.UncaughtExceptionHandler exceptionHandler) {
        mExceptionHandler = exceptionHandler;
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
     * @param clientConfiguration
     */
    public void doAttachBaseContext(Context context, ClientConfiguration clientConfiguration) {
        if (clientConfiguration == null) {
            throw new IllegalArgumentException("ClientConfiguration is null!");
        }
        this.mClientConfiguration = clientConfiguration;
        // 使用HiddenApiBypass绕过Android 14+的Hidden API限制
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            HiddenApiBypass.addHiddenApiExemptions("");
        }
        this.sContext = context;
        String processName = getProcessName(this.sContext);

        if (processName.equals(BlackBoxCore.getHostPkg())) {
            mProcessType = ProcessType.Main;
            initJarEnv();
        } else if (processName.endsWith(this.sContext.getString(R.string.black_box_service_name))) {
            mProcessType = ProcessType.Server;
        } else {
            mProcessType = ProcessType.BAppClient;
        }

        if (this.mProcessType == ProcessType.BAppClient) {
            // if (processName.endsWith("p0")) {
            // android.os.Debug.waitForDebugger();
            // }
            // android.os.Debug.waitForDebugger();
            HookManager.get().init();
        }
        if (this.mProcessType == ProcessType.Server) {
            Intent intent = new Intent();
            intent.setClass(this.sContext, DaemonService.class);
            if (BuildCompat.isOreo()) {
                this.sContext.startForegroundService(intent);
            } else {
                this.sContext.startService(intent);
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

    public AppLifecycleCallback getAppLifecycleCallback() {
        return mAppLifecycleCallback;
    }

    public void setAppLifecycleCallback(AppLifecycleCallback appLifecycleCallback) {
        if (appLifecycleCallback == null) {
            throw new IllegalArgumentException("AppLifecycleCallback is null!");
        }
        mAppLifecycleCallback = appLifecycleCallback;
    }

    // getService 通过ipc跨进程binder
    public IBinder getService(String name) {
        IBinder binder = mServices.get(name);
        if (binder != null && binder.isBinderAlive()) {
            return binder;
        }
        Bundle bundle = new Bundle();
        bundle.putString("_VM_|_server_name_", name);
        Bundle vm = ProviderCall.callSafely(StubManifest.getBindProvider(), "VM", null, bundle);
        assert vm != null;
        binder = BundleCompat.getBinder(vm, "_VM_|_server_");
        mServices.put(name, binder);
        return binder;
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
    @Override
    public String getHostPackageName() {
        return mClientConfiguration.getHostPackageName();
    }

    private void initService() {
        this.instance.getService(ServiceManager.ACTIVITY_MANAGER);
        this.instance.getService(ServiceManager.PACKAGE_MANAGER);
        this.instance.getService(ServiceManager.STORAGE_MANAGER);
        this.instance.getService(ServiceManager.JOB_MANAGER);
    }

    private void initJarEnv() {
        try {
            InputStream open = sContext.getAssets().open("junit.jar");
            FileUtils.copyFile(open, JUNIT_JAR);
        } catch (IOException e) {
            e.printStackTrace();
        }
    }
}
