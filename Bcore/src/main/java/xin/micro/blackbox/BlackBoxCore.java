package xin.micro.blackbox;

import static xin.micro.blackbox.BEnvironmentX.JUNIT_JAR;

import android.annotation.SuppressLint;
import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Process;
import android.util.Log;

import org.lsposed.hiddenapibypass.HiddenApiBypass;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.List;

import mirror.android.app.ActivityThread;
import xin.micro.blackbox.client.ClientMain;
import xin.micro.blackbox.client.hook.HookManager;
import xin.micro.blackbox.client.plugins.PluginManager;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BJobManager;
import xin.micro.blackbox.client.managers.BLocationManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.managers.BStorageManager;
import xin.micro.blackbox.client.managers.BUserManager;
import xin.micro.blackbox.client.managers.ServicesMain;
import xin.micro.blackbox.entity.pm.InstallOption;
import xin.micro.blackbox.entity.pm.InstallResult;
import xin.micro.blackbox.server.DaemonService;
import xin.micro.blackbox.server.link.LinkEncapsulation;
import xin.micro.blackbox.server.user.BUserInfo;
import xin.micro.blackbox.share.ServicesNames;
import xin.micro.blackbox.share.model.ProcessType;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.FileUtils;
import xin.micro.blackbox.utils.SystemLibraryCompat;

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
public class BlackBoxCore {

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

    public static BLocationManager getBLocationManager() {
        return BLocationManager.get();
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

    private BlackBoxCore() {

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
     *                param clientConfiguration <-已移除
     */
    public void doAttachBaseContext(Context context) {
        // 使用HiddenApiBypass绕过Android 14+的Hidden API限制
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            HiddenApiBypass.addHiddenApiExemptions("");
        }
        this.context = context;
        String processName = getProcessName(this.context);
        ProcessCore.getInstance().init(context);
        mProcessType = ProcessCore.getInstance().getProcessType();

        if (this.mProcessType == ProcessType.Main) {
            initJarEnv();
            PluginManager.syncInstalledPlugins(context);
        }

        // 服务端进程 :black 承载所有 BlackBox binder 服务（AMS/PMS/...）。
        // 它必须始终保持前台，否则会落进 cached bucket 被 Android 11+ 的
        // Cached Apps Freezer 冻结，guest 的每次 bindService/resolveService 都会变成
        // "Transaction failed because process frozen" -> DeadObjectException。
        //
        // 这里让“所有”进程都尝试拉起守护服务：
        //  - Main/BAppClient 进程被拉起时通常处于前台，可以合法 startForegroundService，
        //    不受 Android 12+ 后台启动前台服务限制；:black 进程会被顺带创建；
        //  - Server 进程自己再确保一次（它可能是被后台的 BindProvider 访问创建的，
        //    这一次可能被限制，但前两种进程里的调用会兜住）。
        //
        // 注意：必须放在下面的 HookManager.init() 之前执行。虚拟 AMS 一旦安装，
        // guest 进程里的 bindService() 会被 ActivityManagerStub 接管并改写成
        // “绑定虚拟服务”，这里的 keep-alive 绑定就会失效。
        DaemonService.start(this.context);
        if (this.mProcessType != ProcessType.Server) {
            // 第二条保险：用 BIND_IMPORTANT 绑住服务端，把 :black 的 oom_adj
            // 抬到 PERCEPTIBLE，即使前台服务被 ROM 限制也不会被 Freezer 冻结。
            DaemonService.keepAlive(this.context);
        } else {
            // 服务进程是唯一持有 native link 注册表的地方，尽早把监听建好：之后任何被
            // libvmpreload 注入的进程（含没有 ART 的 ls / sh）连上来就能直接注册上，
            // 不必等一次性初始化。失败（库未加载 / bind 不到抽象地址）只打日志，
            // 不影响进程启动。
            LinkEncapsulation.init();
        }

        if (this.mProcessType == ProcessType.BAppClient) {
            // if (processName.endsWith("p0")) {
            // android.os.Debug.waitForDebugger();
            // }
            // android.os.Debug.waitForDebugger();
            ClientMain.getInstance().init();
            HookManager.get().init();
        }
    }

    // Core: 副初始化
    // MainActivity onCreate时调用
    public void doCreate() {
        // fix contentProvider
        if (isVirtualProcess()) {
            ContentProviderDelegate.init();
        }
        // 仅 Main 进程在这里重试：Main 没有安装虚拟 AMS Hook，startForegroundService
        // 走的是真实系统；BAppClient 里的 startService 会被 ActivityManagerStub 改写，
        // 守护服务的拉起已经在 doAttachBaseContext()（Hook 安装前）完成了。
        if (isMainProcess()) {
            DaemonService.start(this.context);
        }
        if (!isServerProcess()) {
            initService();
        }
    }

    public void startActivity(Intent intent, int userId) {
        getBActivityManager().startActivity(intent, userId);
    }

    public boolean launchApk(String packageName, int userId) {
        Intent launchIntentForPackage = BPackageManager.get().getLaunchIntentForPackage(packageName, userId);
        if (launchIntentForPackage == null) {
            return false;
        }
        startActivity(launchIntentForPackage, userId);
        return true;
    }

    public boolean isInstalled(String packageName, int userId) {
        return BPackageManager.get().isInstalled(packageName, userId);
    }

    public void uninstallPackageAsUser(String packageName, int userId) {
        BPackageManager.get().uninstallPackageAsUser(packageName, userId);
    }

    public void uninstallPackage(String packageName) {
        BPackageManager.get().uninstallPackage(packageName);
    }

    public InstallResult installPackageAsUser(String packageName, int userId) {
        try {
            PackageInfo packageInfo = getPackageManager().getPackageInfo(packageName, 0);
            return BPackageManager.get().installPackageAsUser(packageInfo.applicationInfo.sourceDir,
                    InstallOption.installBySystem(), userId);
        } catch (PackageManager.NameNotFoundException e) {
            e.printStackTrace();
            return new InstallResult().installError(e.getMessage());
        }
    }

    public InstallResult installPackageAsUser(File apk, int userId) {
        return BPackageManager.get().installPackageAsUser(apk.getAbsolutePath(), InstallOption.installByStorage(),
                userId);
    }

    public InstallResult installPackageAsUser(Uri apk, int userId) {
        return BPackageManager.get().installPackageAsUser(apk.toString(), InstallOption.installByStorage().makeUriFile(),
                userId);
    }

    public List<ApplicationInfo> getInstalledApplications(int flags, int userId) {
        return BPackageManager.get().getInstalledApplications(flags, userId);
    }

    public List<PackageInfo> getInstalledPackages(int flags, int userId) {
        return BPackageManager.get().getInstalledPackages(flags, userId);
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

    /** 需要在本进程内预热（提前建立 binder 连接）的系统服务。 */
    private static final String[] PRELOAD_SERVICES = {
            ServicesNames.ACTIVITY_MANAGER,
            ServicesNames.PACKAGE_MANAGER,
            ServicesNames.STORAGE_MANAGER,
            ServicesNames.JOB_MANAGER,
    };

    // 必须ProcessType != Service
    private void initService() {
        // 只有在非服务端进程时才需要预获取服务。单个服务拉取失败不能影响其它服务，
        // 因此逐个 try/catch（原先是四段完全相同的复制粘贴）。
        ServicesMain servicesMain = ServicesMain.getInstance();
        for (String serviceName : PRELOAD_SERVICES) {
            try {
                servicesMain.getService(serviceName);
            } catch (Exception e) {
                Log.e(TAG, "[BlackBoxCore] initService: failed to fetch " + serviceName, e);
            }
        }
    }

    private void initJarEnv() {
        try {
            InputStream open = context.getAssets().open("junit.jar");
            FileUtils.copyFile(open, JUNIT_JAR);
            // Android 14+ 的 ART 拒绝加载当前 uid 可写的 dex，落地后立刻置为只读
            SystemLibraryCompat.ensureReadOnly(JUNIT_JAR);
        } catch (IOException e) {
            e.printStackTrace();
        }
    }
}
