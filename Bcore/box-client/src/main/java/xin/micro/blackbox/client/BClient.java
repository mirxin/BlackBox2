package xin.micro.blackbox.client;

import android.app.Activity;
import android.app.Application;
import android.app.Instrumentation;
import android.app.Service;
import android.app.job.JobInfo;
import xin.micro.blackbox.client.managers.BJobManager;
import xin.micro.blackbox.client.managers.BLocationManager;
import android.app.job.JobService;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.ContentProviderClient;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.content.res.Resources;
import android.os.Binder;
import android.os.Build;
import android.os.ConditionVariable;
import android.os.Handler;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Looper;
import android.os.RemoteException;
import android.os.StrictMode;
import android.text.TextUtils;
import android.util.Log;
import android.webkit.WebView;

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.security.Security;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Iterator;
import java.util.List;
import java.util.Map;
import java.io.File;

import mirror.android.app.ActivityManagerNative;
import mirror.android.app.ActivityThread;
import mirror.android.app.ActivityThreadNMR1;
import mirror.android.app.ActivityThreadQ;
import mirror.android.app.ContextImpl;
import mirror.android.app.LoadedApk;
import mirror.android.security.net.config.NetworkSecurityConfigProvider;
import mirror.com.android.internal.content.ReferrerIntent;
import mirror.dalvik.system.VMRuntime;
import xin.micro.blackbox.BEnvironmentX;
import xin.micro.blackbox.PathRedirect;
import xin.micro.blackbox.client.arthook.QQHacker;
import xin.micro.blackbox.client.hook.HookManager;
import xin.micro.blackbox.client.hook.delegate.ActivityLifecycleDelegate;
import xin.micro.blackbox.client.hook.delegate.AppInstrumentation;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.client.hook.env.GuestOatProbe;
import xin.micro.blackbox.client.hook.env.VirtualRuntime;
import xin.micro.blackbox.client.hook.fixer.ContextFixer;
import xin.micro.blackbox.client.hook.proxies.global.AntiDetectHelper;
import xin.micro.blackbox.client.hook.proxies.global.ClassLoaderStub;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.stub.ClientServiceManager;
import xin.micro.blackbox.client.utils.AppCompatCompat;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.am.ReceiverData;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.share.plugins.PluginEvent;
import xin.micro.blackbox.share.plugins.PluginManager;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.SystemLibraryCompat;
import xin.micro.blackbox.utils.compat.ActivityManagerCompat;
import xin.micro.blackbox.utils.compat.StrictModeCompat;

/**
 * Created by Milk on 3/31/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶 つ０
 * しーＪ
 * 此处无Bug
 */
/**
 * 
 * 绑定虚拟应用程序（bindApplication）
 * 
 * 创建虚拟服务（createService/createJobService）
 * 
 * 管理ContentProvider代理
 * 
 * 处理Activity生命周期
 */
public class BClient extends IBClient.Stub {
    public static final String TAG = "BClient";

    private static final BClient INSTANCE = new BClient(); //自初始化
    private AppBindData boundApplication;
    private Application initialApplication;
    private ClientConfig clientConfig;
    private List<ProviderInfo> providers = new ArrayList<>();
    /**
     * bind 阶段因加固壳尚未解密/挂载真实 dex 而无法实例化的 provider。
     * 壳通常在 Application.onCreate 里才把 classes*.dex 挂上 ClassLoader，
     * 所以这里先跳过，等 onCreate 执行完再重试一次。
     */
    private final List<ProviderInfo> deferredProviders = new ArrayList<>();
    /**
     * 写进 framework {@code ActivityThread.AppBindData.providers} 的列表，<b>故意保持为空</b>。
     *
     * <p>加固壳（典型：网易易盾 {@code com.netease.android.protect.StubApp}）会在
     * {@code Application.onCreate} 里把这个列表再交给
     * {@code ActivityThread.installContentProviders} 重新安装一遍，而且它不吞异常。
     * 这个「重装」在本环境里一定会出问题：
     * <ul>
     *   <li>类还没挂上的 provider 会抛 {@code NoClassDefFoundError}；</li>
     *   <li>已经装好的 provider 会被第二次 {@code attachInfo}，而 attachInfo 并不幂等，
     *       例如 {@code com.volcengine.zeus.FileProvider} 第二次会抛
     *       {@code SecurityException: 仅允许定义一个FileProvider}。</li>
     * </ul>
     * 两种情况都会让异常冒回壳的 native 代码，在 JNI 边界被 {@code -Xcheck:jni} 抓到直接
     * abort 整个进程。所以这里给 framework 一个空列表，guest 的 provider 全部由 BlackBox
     * 自己安装（{@link #installProviders} / {@link #retryDeferredProviders}），
     * 既避免重复 attachInfo，也避免壳把进程带崩。完整列表仍保留在 {@link #providers}。
     */
    private final List<ProviderInfo> advertisedProviders = new ArrayList<>();

    public static final int HANDLE_FINISH = 0;
    public static final int HANDLE_NEW_INTENT = 0;

    private final Handler mainHandler = new Handler(Looper.getMainLooper());

    public static BClient getClient() {
        return INSTANCE;
    }

    public void initProcess(ClientConfig clientConfig) {
        if (getClient().clientConfig != null) {
            // 该进程已被attach
            throw new RuntimeException("reject init process: " + clientConfig.processName + ", this process is : "
                    + getClient().clientConfig.processName);
        }
        getClient().clientConfig = clientConfig;

        Log.e(TAG, "EVENT: Client Init Process");

        VMCore.load();
        // 把 vpid 交给 native：link 会按它向宿主 :black 的 service 注册，并拿回完整
        // clientconfig（目录前缀 / user id / 宿主包名 / 身份）。之后 io 重定向不再需要
        // 单独下发 setUserId / set*DirectoryPrefix / setHostPackageName。
        VMCore.native_setVpid(clientConfig.vpid);
        VMCore.native_initIoRedirect();

        //java space的实现 见 DEVELPOER.md
        // 与 native 的 RedirectSnapshot.vpid 同步（DEVELOPER.md 要求 PathRedirect 与
        // redirect.cpp 的配置保持同构）：vpid 不参与路径映射，只是配置元数据。
        PathRedirect.setVpid(clientConfig.vpid);
        PathRedirect.configure(clientConfig.userId,
                                 BEnvironmentX.getVirtualRoot().getAbsolutePath(),
                                 BEnvironmentX.getExternalVirtualRoot().getAbsolutePath(),
                                 ProcessCore.getInstance().getHostPackageName());

        // 真机上 /data/misc/profiles/{cur,ref}/… 由 installd 在安装阶段建好；虚拟树里没有
        // installd，而 /data/misc 又被重定向了进来，于是 ART 的 ProfileSaver 每次保存 profile
        // 都因父目录缺失而 ENOENT（"Failed to create temp profile file …"）。宿主和当前访客
        // 的目录在这里一起补上，只建一次，后续 ProfileSaver 正常落盘。
        BEnvironmentX.createSystemDirs(ProcessCore.getInstance().getHostPackageName(), clientConfig.userId);
        BEnvironmentX.createSystemDirs(clientConfig.packageName, clientConfig.userId);
        PluginManager.dispatchEvent(PluginEvent.ON_CLIENT_INIT, clientConfig);
    }

    public boolean isInit() {
        return boundApplication != null;
    }

    public Service createService(ServiceInfo serviceInfo) {
        if (!BClient.getClient().isInit()) {
            BClient.getClient().bindApplication(serviceInfo.packageName, serviceInfo.processName);
        }
        ClassLoader classLoader = LoadedApk.getClassLoader.call(boundApplication.info);
        Service service;
        try {
            service = (Service) classLoader.loadClass(serviceInfo.name).newInstance();
        } catch (Exception e) {
            throw new RuntimeException(
                    "Unable to instantiate service " + serviceInfo.name
                            + ": " + e.toString(),
                    e);
        }

        try {
            Context context = ProcessCore.getInstance().getContext().createPackageContext(
                    serviceInfo.packageName,
                    Context.CONTEXT_INCLUDE_CODE | Context.CONTEXT_IGNORE_SECURITY);
            ContextImpl.setOuterContext.call(context, service);
            mirror.android.app.Service.attach.call(
                    service,
                    context,
                    BClient.mainThread(),
                    serviceInfo.name,
                    BClient.getClient().getActivityThread(),
                    initialApplication,
                    ActivityManagerNative.getDefault.call());
            ContextFixer.fix(context);
            service.onCreate();
            return service;
        } catch (Exception e) {
            throw new RuntimeException(
                    "Unable to create service " + serviceInfo.name
                            + ": " + e.toString(),
                    e);
        }
    }

    public JobService createJobService(ServiceInfo serviceInfo) {
        if (!BClient.getClient().isInit()) {
            BClient.getClient().bindApplication(serviceInfo.packageName, serviceInfo.processName);
        }
        ClassLoader classLoader = LoadedApk.getClassLoader.call(boundApplication.info);
        JobService service;
        try {
            service = (JobService) classLoader.loadClass(serviceInfo.name).newInstance();
        } catch (Exception e) {
            throw new RuntimeException(
                    "Unable to instantiate service " + serviceInfo.name
                            + ": " + e.toString(),
                    e);
        }

        try {
            Context context = ProcessCore.getInstance().getContext().createPackageContext(
                    serviceInfo.packageName,
                    Context.CONTEXT_INCLUDE_CODE | Context.CONTEXT_IGNORE_SECURITY);
            ContextImpl.setOuterContext.call(context, service);
            mirror.android.app.Service.attach.call(
                    service,
                    context,
                    BClient.mainThread(),
                    serviceInfo.name,
                    BClient.getClient().getActivityThread(),
                    initialApplication,
                    ActivityManagerNative.getDefault.call());
            ContextFixer.fix(context);
            service.onCreate();
            service.onBind(null);
            return service;
        } catch (Exception e) {
            throw new RuntimeException(
                    "Unable to create JobService " + serviceInfo.name
                            + ": " + e.toString(),
                    e);
        }
    }

    // =============================
    // Application Loader
    // =============================
    @Override
    public void bindApplication() {
        if (!isInit()) {
            bindApplication(getVPackageName(), getVProcessName());
        }
    }

    public void bindApplication(final String packageName, final String processName) {
        PluginManager.dispatchEvent(PluginEvent.ON_CLIENT_BIND_APPLICATION, packageName, processName);
        if (Looper.myLooper() != Looper.getMainLooper()) {
            final ConditionVariable conditionVariable = new ConditionVariable();
            new Handler(Looper.getMainLooper()).post(new Runnable() {
                @Override
                public void run() {
                    handleBindApplication(packageName, processName);
                    conditionVariable.open();
                }
            });
            conditionVariable.block();
        } else {
            handleBindApplication(packageName, processName);
        }
    }

    public static class CrashHandler implements Thread.UncaughtExceptionHandler {
        private Thread.UncaughtExceptionHandler defaultHandler;

        public static void create() {
            new CrashHandler();
        }

        public CrashHandler() {
            defaultHandler = Thread.getDefaultUncaughtExceptionHandler();
            Thread.setDefaultUncaughtExceptionHandler(this);
        }

        @Override
        public void uncaughtException(Thread t, Throwable e) {
            Thread.UncaughtExceptionHandler handler = ProcessCore.getInstance().getExceptionHandler();
            if (handler != null) {
                handler.uncaughtException(t, e);
            }
            defaultHandler.uncaughtException(t, e);
        }
    }

    public synchronized void handleBindApplication(String packageName, String processName) {
        Log.i("[CoreApp]", "EVENT: handleBindApplication");
        try {
            CrashHandler.create();
        } catch (Throwable ignored) {
        }

        PackageInfo packageInfo = BPackageManager.get().getPackageInfo(packageName,
                PackageManager.GET_PROVIDERS, BClient.getUserId());

        if (packageInfo == null) {

            throw new RuntimeException("packageInfo is null");
        }

        ApplicationInfo applicationInfo = packageInfo.applicationInfo;

        if (packageInfo.providers == null) {
            packageInfo.providers = new ProviderInfo[] {};
        }
        providers.addAll(Arrays.asList(packageInfo.providers));

        Object boundApplication = ActivityThread.mBoundApplication.get(BClient.mainThread());
        Context packageContext = createPackageContext(applicationInfo);
        Object loadedApk = ContextImpl.mPackageInfo.get(packageContext);
        LoadedApk.mSecurityViolation.set(loadedApk, false);
        // fix applicationInfo
        LoadedApk.mApplicationInfo.set(loadedApk, applicationInfo);
        applyGuestSplitApks(loadedApk, applicationInfo);
        installGuestResources(applicationInfo, packageContext);
        sanitizeNetworkSecurityConfigResource(applicationInfo, packageContext);
        logGuestApkState(applicationInfo);

        // 插件装载点（BEFORE_APPLICATION_CREATE）。必须放在 Application 创建之前
        // （下面 LoadedApk.makeApplication）：
        // 插件常常直接 hook 访客的 Application / 首个 Activity，晚于 makeApplication
        // 就会错过 attachBaseContext，典型表现是「插件日志有、hook 不生效」。同时也必须
        // 在 VMCore.load()（ClientMain.init 里已做）之后 —— 插件若用 LSPlant，它是在
        // libvmcore.so 的 JNI_OnLoad 里初始化的。
        //
        // 只在这一处派发：老版本曾在 AppInstrumentation.newApplication 里做同样的事，
        // 那会在每个 Activity/Service 首次创建 classloader 时重复触发。
        //
        // Xposed 支持以前是这里的硬编码调用（XposedSupport.install），现在它已经变成一个
        // 普通插件，通过本事件拿访客 ClassLoader / ApplicationInfo。
        try {
            ClassLoader guestClassLoader =
                    (ClassLoader) LoadedApk.getClassLoader.call(loadedApk);
            PluginManager.dispatchEvent(PluginEvent.BEFORE_APPLICATION_CREATE,
                    packageName, processName, guestClassLoader, applicationInfo);
        } catch (Throwable e) {
            // 插件是可选能力，任何失败都只记日志，不能影响访客启动
            Log.e(TAG, "plugin BEFORE_APPLICATION_CREATE failed: " + e);
        }

        // 兜底注入系统库：framework 会按 ApplicationInfo.sharedLibraryFiles 构建 vapp 的
        // ClassLoader，但部分 ROM / Android 版本的实现有差异（Android 12+ 只认 .apk 结尾的
        // 路径）。这里在应用类被大量加载之前探测一次，缺失就把系统库直接挂到 ClassLoader 上，
        // 解决 NoClassDefFoundError: org.apache.http.* 之类的崩溃。
        try {
            ClassLoader appClassLoader = (ClassLoader) LoadedApk.getClassLoader.call(loadedApk);
            SystemLibraryCompat.ensureApacheHttpLoaded(applicationInfo, appClassLoader);
        } catch (Throwable e) {
            Log.e(TAG, "ensure system libraries failed: " + e);
        }
        // 诊断：访客的 oat/vdex 到底有没有被 ART 用上（见 GuestOatProbe 的注释）。
        try {
            ClassLoader appClassLoader = (ClassLoader) LoadedApk.getClassLoader.call(loadedApk);
            GuestOatProbe.dump(applicationInfo, appClassLoader);
        } catch (Throwable e) {
            Log.e(TAG, "oat probe failed: " + e);
        }
        int targetSdkVersion = applicationInfo.targetSdkVersion;
        if (targetSdkVersion < Build.VERSION_CODES.GINGERBREAD) {
            StrictMode.ThreadPolicy newPolicy = new StrictMode.ThreadPolicy.Builder(StrictMode.getThreadPolicy())
                    .permitNetwork().build();
            StrictMode.setThreadPolicy(newPolicy);
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
            if (targetSdkVersion < Build.VERSION_CODES.N) {
                StrictModeCompat.disableDeathOnFileUriExposure();
            }
        }

        try {
            VMRuntime.setTargetSdkVersion.call(VMRuntime.getRuntime.call(), applicationInfo.targetSdkVersion);
        } catch (Exception e) {
        }

        // 宿主进程是按宿主的 targetSdkVersion 绑定的，framework 已把宿主的“已禁用兼容性开关”
        // 装进 AppCompatCallbacks；这里按虚拟 app 自己的 targetSdkVersion 修正回来，避免
        // targetSdk<31 的老应用被 S+/U+ 规则误伤（典型：PendingIntent.checkPendingIntent 抛出
        // “Targeting S+ ... requires that one of FLAG_IMMUTABLE or FLAG_MUTABLE”）。
        // PS: AI的 Magic Change 至少我没看懂
        AppCompatCompat.applyForGuest(targetSdkVersion);

        // VMCore.init(Build.VERSION.SDK_INT);// 初始化Native
        // assert packageContext != null;
        // IOManager.get().enableRedirect(packageContext);

        AppBindData bindData = new AppBindData();
        bindData.appInfo = applicationInfo;
        bindData.processName = processName;
        bindData.info = loadedApk;
        // 只给 framework 一个空列表：加固壳会在 onCreate 里拿它重装 provider，
        // 重装非幂等（attachInfo 二次调用会抛 SecurityException / NoClassDefFoundError）。
        // guest 的 provider 由 BlackBox 自己按 providers 安装。
        bindData.providers = advertisedProviders;

        try {
            ActivityThread.AppBindData.instrumentationName.set(boundApplication,
                    new ComponentName(bindData.appInfo.packageName, Instrumentation.class.getName()));
            ActivityThread.AppBindData.appInfo.set(boundApplication, bindData.appInfo);
            ActivityThread.AppBindData.info.set(boundApplication, bindData.info);
            ActivityThread.AppBindData.processName.set(boundApplication, bindData.processName);
            ActivityThread.AppBindData.providers.set(boundApplication, bindData.providers);

        } catch (Exception e) {

        }
        this.boundApplication = bindData;

        // ssl适配
        if (NetworkSecurityConfigProvider.install != null) {
            Security.removeProvider("AndroidNSSP");
            NetworkSecurityConfigProvider.install.call(packageContext);
        }

        // 在创建 Application 之前就把进程名（argv0）改成访客进程名。
        //
        // 部分加固壳（典型：网易易盾普通版 com.netease.android.protect.StubApp）会在
        // Application.attachBaseContext 里读 /proc/self/cmdline 和 getPackageName() 比较，
        // 只有两者相等才认为“当前进程是本应用的进程”，才会去解密/落地 classes*.dex。
        // 原来的 setupRuntime（内部 Process.setArgV0）放在 makeApplication 之后调用，
        // 于是 attachBaseContext 阶段 cmdline 仍是宿主进程名（xin.micro.blackboxa64:pX），
        // 壳判定不合法 → 跳过解密 → 随后 StubApp.a() 里
        // new CountDownLatch(已解密 dex 数 - 1) 拿到 -1 抛 IllegalArgumentException: count <
        // 0。
        try {
            VirtualRuntime.setupRuntime(bindData.processName, applicationInfo);
        } catch (Throwable e) {
            Log.e(TAG, "setupRuntime before makeApplication failed: " + e);
        }

        // Ported from the upstream snapshot's BActivityThread: Android P+ refuses to use WebView in
        // a non-default process unless WebView.setDataDirectorySuffix(suffix) has been called first.
        // Every guest app runs inside a host process, so without this any WebView usage throws.
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            try {
                WebView.setDataDirectorySuffix(
                        BClient.getUserId() + ":" + packageName + ":" + processName);
            } catch (Throwable e) {
                Log.w(TAG, "setDataDirectorySuffix failed: " + e);
            }
        }

        // Pull the host-configured fake location into this process's DeviceConfig, which is what
        // LocationManagerStub / FakeLocationDispatcher read. Without this the fake-location stack
        // was unreachable because nothing ever wrote DeviceConfig.
        try {
            BLocationManager.get().applyToDeviceConfig(packageName, BClient.getUserId());
        } catch (Throwable e) {
            Log.w(TAG, "apply fake location config failed: " + e);
        }

        Application application = null;
        try {
            // [已停用] AppLifecycleCallback (2026-02-21)
            // 原设计存在跨进程通信问题，待 EventManager 实现后重新设计
            // BlackBoxCore.get().getAppLifecycleCallback().beforeCreateApplication(...)

            try {
                application = LoadedApk.makeApplication.call(loadedApk, false, null);
            } catch (Exception e) {
                Log.e(TAG, "Error makeApplocation Err: " + e.getMessage());
                // 尝试调试 makeApplication 内部
                try {
                    // 尝试调用 makeApplication 的非反射版本
                    Method makeAppMethod = loadedApk.getClass().getDeclaredMethod("makeApplication", boolean.class,
                            Instrumentation.class);
                    makeAppMethod.setAccessible(true);
                    application = (Application) makeAppMethod.invoke(loadedApk, false, null);

                } catch (Exception e2) {
                    Log.e(TAG, "Error makeApplocation2 Err: " + e2.getMessage());
                }
            }

            if (application == null) {

                // 检查 loadedApk 的 mApplication 字段
                try {
                    Field applicationField = loadedApk.getClass().getDeclaredField("mApplication");
                    applicationField.setAccessible(true);
                    Object loadedApkApp = applicationField.get(loadedApk);

                    // 尝试手动创建 Application
                    if (applicationInfo.className != null) {
                        try {
                            Class<?> appClass = packageContext.getClassLoader().loadClass(applicationInfo.className);
                            application = (Application) appClass.newInstance();
                        } catch (Exception e) {

                        }
                    }
                } catch (Exception e) {

                }
            }

            initialApplication = application;
            ActivityThread.mInitialApplication.set(BClient.mainThread(), initialApplication);
            ContextFixer.fix((Context) ActivityThread.getSystemContext.call(BClient.mainThread()));
            ContextFixer.fix(initialApplication);
            installProviders(initialApplication, bindData.processName, providers);

            // [已停用] AppLifecycleCallback - beforeApplicationOnCreate
            // BlackBoxCore.get().getAppLifecycleCallback().beforeApplicationOnCreate(...)

            if (application == null) {

                throw new NullPointerException("application is null");
            }
            AppInstrumentation.get().callApplicationOnCreate(application);

            // 让虚拟 app 自己的日志进入 logcat。
            //
            // QQ 的网络/连接诊断全部走 QLog，而 QLog 在 UIN_REPORTLOG_LEVEL 达到阈值前
            // 不会调用 android.util.Log，所以只看 logcat 是看不到“无网络”的真实原因的。
            // 放在 onCreate 之后调用：此时 QQ 自己已经初始化过 QLog 的 <clinit>，
            // 我们只是改一个静态标志位，不会抢在 QQ 之前强制初始化它的类。
            try {
                QQHacker.enableQqLogOutput(bindData.appInfo.packageName, application.getClassLoader());
            } catch (Throwable e) {
                Log.e(TAG, "enable guest log output failed: " + e);
            }

            // 加固壳（如网易易盾 StubApp）往往在 Application.onCreate 里才解密并挂载真实的
            // classes*.dex。bind 阶段解析不到的 provider 这时再装一次，避免
            // NoClassDefFoundError: androidx.core.content.FileProvider 之类的崩溃。
            retryDeferredProviders(initialApplication);

            // 把 guest 的 Application 一并交给插件：插件的 DexClassLoader 父加载器是宿主
            // (box-client) 的加载器，看不到访客 APK 里的类；插件要想 Class.forName 访客的类
            // (例如 com.tencent.mobileqq.*)，必须用这里传下去的 application.getClassLoader()。
            PluginManager.dispatchEvent(PluginEvent.AFTER_APPLICATION_CREATE,
                    packageName, processName, application);

            registerReceivers(initialApplication);
            application.registerActivityLifecycleCallbacks(new ActivityLifecycleDelegate());
            HookManager.get().checkEnv(HCallbackStub.class);
        } catch (Exception e) {

            e.printStackTrace();
            throw new RuntimeException("Unable to makeApplication", e);
        }
        VirtualRuntime.setupRuntime(bindData.processName, applicationInfo);
    }

    // 把 split APK（App Bundle）路径同步给 framework 的 LoadedApk。
    //
    // LoadedApk 只在 setApplicationInfo() 里从 ApplicationInfo 读一次 split 路径，存进
    // mSplitAppDirs / mSplitResDirs，之后 getSplitPaths() 返回的就是这两个字段。我们在
    // bind 阶段直接替换了 mApplicationInfo，framework 不会重算，所以这里补写一次，
    // 保证 split 里的资源能进 Resources 的 AssetManager。
    private static void applyGuestSplitApks(Object loadedApk, ApplicationInfo applicationInfo) {
        String[] splitDirs = getGuestSplitDirs(applicationInfo);
        if (loadedApk == null || splitDirs == null) {
            return;
        }
        if (LoadedApk.mSplitResDirs != null) {
            LoadedApk.mSplitResDirs.set(loadedApk, splitDirs);
        }
        if (LoadedApk.mSplitAppDirs != null) {
            LoadedApk.mSplitAppDirs.set(loadedApk, splitDirs);
        }
        Log.i(TAG, "guest split apks: " + Arrays.toString(splitDirs));
    }

    // 访客的 split APK 路径。framework 对「uid 不是自己」的进程用 splitPublicSourceDirs，
    // 这里两份都兜底；已经不存在的路径直接丢掉，否则 addAssetPath 会静默失败。
    private static String[] getGuestSplitDirs(ApplicationInfo applicationInfo) {
        if (applicationInfo == null) {
            return null;
        }
        String[] splitDirs = filterReadableSplits(applicationInfo.splitSourceDirs);
        if (splitDirs == null) {
            splitDirs = filterReadableSplits(applicationInfo.splitPublicSourceDirs);
        }
        return splitDirs;
    }

    private static String[] filterReadableSplits(String[] splitDirs) {
        if (splitDirs == null || splitDirs.length == 0) {
            return null;
        }
        List<String> readable = new ArrayList<>(splitDirs.length);
        for (String splitDir : splitDirs) {
            if (splitDir == null) {
                continue;
            }
            File file = new File(splitDir);
            if (!file.isFile() || !file.canRead()) {
                Log.w(TAG, "guest split apk is not readable: " + splitDir);
                continue;
            }
            readable.add(splitDir);
        }
        return readable.isEmpty() ? null : readable.toArray(new String[0]);
    }

    // util method
    //
    // 把访客 APK 的资源路径补进 framework 已经托管的 AssetManager，而**不要**自己
    // new Resources 再写回 LoadedApk.mResources / ContextImpl.mResources。
    //
    // 为什么自建 Resources 会打死访客（Android 15/16）：
    //   Resources(AssetManager, DisplayMetrics, Configuration) 会先 this(null) ->
    //   Resources(ClassLoader)，后者调用
    //   ResourcesManager.registerAllResourcesReference(this)，把这个对象登记进
    //   mAllResourceReferences。之后只要有组件（典型如 WebView）注册 shared-lib
    //   assets，ResourcesManager.appendLibAssetsLocked() 就会走到
    //   redirectAllResourcesToNewImplLocked()：对“应用自建、ResourcesManager 不
    //   认识”的 Resources，它会 new ResourcesImpl(oldImpl) 并 r.setImpl(newImpl)，
    //   把底层 AssetManager 整个换掉。
    //   于是 framework 自己给我们这个 context 建的那个 ResourcesImpl 被丢弃
    //   （日志里的 "ResourcesManager: Found a null ResourcesImpl, skipped."），
    //   我们自建的 AssetManager 也会被换下。被换下的 AssetManager 之后被 GC，
    //   AssetManager.finalize() 无条件 nativeDestroy() 掉它自己的 ResTable；而访客
    //   手里还有指向该 ResTable 的 Resources/Theme，下一次访问或释放命中的就是已释放
    //   内存，表现为 "scudo: Scudo ERROR: invalid chunk state when deallocating
    //   address"（两份日志都是这个签名）。
    //
    // 直接往 framework 托管的 AssetManager 追加资源路径没有这个问题：
    // AssetManager.addAssetPath() 内部按 ApkAssets.getAssetPath() 去重，路径已存在
    // 时是 no-op；ResourcesManager 重建 ResourcesImpl 时会用 ResourcesKey（其
    // resDir 就是访客 ApplicationInfo.sourceDir）重新加载同一批路径，不会丢资源。
    private void installGuestResources(ApplicationInfo applicationInfo, Context packageContext) {
        try {
            Resources guestResources = packageContext.getResources();
            android.content.res.AssetManager assets = guestResources.getAssets();
            int baseCookie = mirror.android.content.res.AssetManager.addAssetPath.call(assets,
                    applicationInfo.sourceDir);
            if (baseCookie == 0) {
                Log.e(TAG, "unable to add guest APK resource path: " + applicationInfo.sourceDir);
                return;
            }
            String[] splitDirs = getGuestSplitDirs(applicationInfo);
            if (splitDirs != null) {
                for (String splitSourceDir : splitDirs) {
                    Integer splitCookie = mirror.android.content.res.AssetManager.addAssetPath
                            .call(assets, splitSourceDir);
                    if (splitCookie == null || splitCookie == 0) {
                        Log.w(TAG, "unable to add guest split APK resource path: " + splitSourceDir);
                    }
                }
            }
            logMissingGuestResource(guestResources, getNetworkSecurityConfigResourceId(applicationInfo),
                    "network security config", applicationInfo.sourceDir);
            logMissingGuestResource(guestResources, applicationInfo.labelRes,
                    "application label", applicationInfo.sourceDir);
        } catch (Throwable e) {
            Log.e(TAG, "unable to install guest APK resources", e);
        }
    }

    // 诊断用：把访客 APK / split 的路径、大小、能否作为 ZIP 打开打进日志。
    //
    // 访客解压 assets 用的是它自己的 zip 实现；如果它读到的是 BlackBox 拷贝进虚拟
    // 目录的 base.apk，而这个拷贝被截断/损坏过，就会报
    //   Unity: Inflate Error: invalid code lengths set (... result: fffffffd)
    // 这里在 bind 阶段把真实路径抖出来，便于区分 BlackBox 到底把访客指向了
    // 系统里那份完整 APK，还是虚拟目录里那份可能坏掉的副本。
    private void logGuestApkState(ApplicationInfo applicationInfo) {
        try {
            java.util.List<String> paths = new java.util.ArrayList<>();
            if (applicationInfo.sourceDir != null) {
                paths.add(applicationInfo.sourceDir);
            }
            String[] splitDirs = getGuestSplitDirs(applicationInfo);
            if (splitDirs != null) {
                java.util.Collections.addAll(paths, splitDirs);
            }
            for (String path : paths) {
                File file = new File(path);
                try (java.util.zip.ZipFile zip = new java.util.zip.ZipFile(file)) {
                    Log.i(TAG, "guest apk " + path + " size=" + file.length()
                            + " entries=" + zip.size());
                } catch (Throwable e) {
                    Log.e(TAG, "guest apk is not a readable zip: " + path
                            + " size=" + file.length(), e);
                }
            }
        } catch (Throwable ignored) {
        }
    }

    private int getNetworkSecurityConfigResourceId(ApplicationInfo applicationInfo) {
        try {
            Field configField = ApplicationInfo.class.getDeclaredField("networkSecurityConfigRes");
            configField.setAccessible(true);
            return configField.getInt(applicationInfo);
        } catch (Throwable e) {
            Log.w(TAG, "unable to read guest network security config resource", e);
            return 0;
        }
    }

    private void logMissingGuestResource(Resources resources, int resourceId, String resourceName, String sourceDir) {
        if (resourceId == 0) {
            return;
        }
        try {
            resources.getResourceEntryName(resourceId);
        } catch (Resources.NotFoundException e) {
            Log.e(TAG, "guest APK resource table is missing " + resourceName + " 0x"
                    + Integer.toHexString(resourceId) + " (" + sourceDir + ")", e);
        }
    }

    // util method
    private void sanitizeNetworkSecurityConfigResource(ApplicationInfo applicationInfo, Context packageContext) {
        try {
            Field configField = ApplicationInfo.class.getDeclaredField("networkSecurityConfigRes");
            configField.setAccessible(true);
            int resourceId = configField.getInt(applicationInfo);
            if (resourceId == 0) {
                return;
            }
            try {
                packageContext.getResources().getResourceEntryName(resourceId);
            } catch (Resources.NotFoundException e) {
                configField.setInt(applicationInfo, 0);
                Log.w(TAG, "guest network security config resource is unavailable; using platform defaults", e);
            }
        } catch (Throwable e) {
            Log.w(TAG, "unable to validate guest network security config resource", e);
        }
    }

    // util method
    private Context createPackageContext(ApplicationInfo info) {
        try {
            return ProcessCore.getInstance().getContext().createPackageContext(info.packageName,
                    Context.CONTEXT_INCLUDE_CODE | Context.CONTEXT_IGNORE_SECURITY);
        } catch (Exception e) {
            e.printStackTrace();
        }
        return null;
    }

    // util method is used by handleBindApplication
    private void installProviders(Context context, String processName, List<ProviderInfo> provider) {
        long origId = Binder.clearCallingIdentity();
        try {
            for (ProviderInfo providerInfo : provider) {
                try {
                    if (processName.equals(providerInfo.processName)) {
                        if (!installProvider(context, providerInfo)) {
                            deferredProviders.add(providerInfo);
                        }
                    }
                } catch (Throwable ignored) {
                }
            }
        } finally {
            Binder.restoreCallingIdentity(origId);
            ContentProviderDelegate.init();
        }
    }

    /**
     * 安装单个 guest provider。
     *
     * <p>关键点：必须在交给 framework 之前，自己用纯 Java 的 {@link ClassLoader#loadClass}
     * 确认 provider 类能解析。{@code ActivityThread.installProvider} 内部会走
     * {@code AppComponentFactory.instantiateProvider}，类缺失时会抛出
     * {@code NoClassDefFoundError}；加固壳（如网易易盾
     * {@code com.netease.android.protect.StubApp}）的 native 代码随后在 JNI 边界上撞到这个
     * pending exception 会直接 abort（logcat: {@code -Xcheck:jni} + {@code runtime.cc:722}
     * {@code in call to GetFieldID}），Java 层的 try/catch 根本救不回来。
     * 所以这里先探测，缺失就跳过并交给 {@link #retryDeferredProviders}。
     *
     * @return true 表示安装成功；false 表示当前还装不了，需要等 Application.onCreate 之后再试
     */
    private boolean installProvider(Context context, ProviderInfo providerInfo) {
        if (providerInfo == null) {
            return true;
        }
        String className = providerInfo.name;
        if (TextUtils.isEmpty(className)) {
            return true;
        }
        // manifest 里允许写成 ".MyProvider" 这种相对类名
        if (className.startsWith(".") && !TextUtils.isEmpty(providerInfo.packageName)) {
            className = providerInfo.packageName + className;
        }
        // A provider that exists only to detect the sandbox can kill the guest process from its
        // onCreate (ported from the upstream snapshot's BActivityThread); known-broken provider
        // classes must never be instantiated either.
        if (AntiDetectHelper.isAntiDetectProvider(className)) {
            Slog.w(TAG, "skip anti-detect provider: " + className
                    + " (authority=" + providerInfo.authority + ")");
            return true;
        }
        if (ClassLoaderStub.isProblematicClass(className)) {
            Slog.w(TAG, "skip problematic provider class: " + className);
            return true;
        }
        ClassLoader classLoader = context == null ? null : context.getClassLoader();
        if (classLoader == null || !isClassAvailable(classLoader, className)) {
            Slog.w(TAG, "provider class not available yet, defer: " + className
                    + " (authority=" + providerInfo.authority + ")");
            return false;
        }
        try {
            ActivityThread.installProvider(BClient.mainThread(), context, providerInfo, null);
            return true;
        } catch (Throwable e) {
            Slog.w(TAG, "install provider failed, defer: " + className
                    + " (authority=" + providerInfo.authority + ")", e);
            return false;
        }
    }

    private static boolean isClassAvailable(ClassLoader classLoader, String className) {
        try {
            // 不触发类初始化，只确认能解析到；缺父类/静态块失败也会在这里变成可捕获的 Throwable
            classLoader.loadClass(className);
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    /**
     * bind 阶段没装上的 provider，等 Application.onCreate 跑完后再装一次。
     *
     * <p>加固壳一般在这时候才解密并挂载真实的 classes*.dex；此时
     * {@code LoadedApk#getClassLoader()} 已经能解析到 guest 自己的类（包括 androidx 等库），
     * provider 也就能正常实例化了。仍然装不上的直接跳过并记日志——宁可少一个 provider，
     * 也不能让缺失的 provider 类把整个进程带崩。
     */
    private void retryDeferredProviders(Context context) {
        if (deferredProviders.isEmpty() || context == null) {
            return;
        }
        long origId = Binder.clearCallingIdentity();
        try {
            Iterator<ProviderInfo> iterator = deferredProviders.iterator();
            while (iterator.hasNext()) {
                ProviderInfo providerInfo = iterator.next();
                if (installProvider(context, providerInfo)) {
                    iterator.remove();
                }
            }
        } finally {
            Binder.restoreCallingIdentity(origId);
        }
        for (ProviderInfo providerInfo : deferredProviders) {
            Slog.w(TAG, "provider still unavailable after Application.onCreate, skipped: "
                    + providerInfo.name + " (authority=" + providerInfo.authority + ")");
        }
        deferredProviders.clear();
        ContentProviderDelegate.init();
    }

    // util method is used by handleBindApplication
    public void registerReceivers(Application application) {
        try {
            Intent intent = new Intent();
            intent.setPackage(application.getPackageName());
            List<ResolveInfo> resolves = BPackageManager.get().queryBroadcastReceivers(intent,
                    PackageManager.GET_RESOLVED_FILTER, null, BClient.getUserId());
            for (ResolveInfo resolve : resolves) {
                try {
                    if (resolve.activityInfo.processName != null
                            && !resolve.activityInfo.processName.equals(BClient.getVProcessName())) {
                        continue;
                    }
                    BroadcastReceiver broadcastReceiver = (BroadcastReceiver) initialApplication.getClassLoader()
                            .loadClass(resolve.activityInfo.name).newInstance();
                    initialApplication.registerReceiver(broadcastReceiver, resolve.filter);
                } catch (Throwable e) {
                    // e.printStackTrace();
                    Slog.d(TAG, "Unable to registerReceiver " + resolve.activityInfo.name
                            + ": " + e.toString());
                }
            }
        } catch (Throwable throwable) {
            throwable.printStackTrace();
        }
    }

    // =============================

    @Override
    public IBinder getActivityThread() {
        return ActivityThread.getApplicationThread.call(BClient.mainThread());
    }

    @Override
    public void stopService(ComponentName componentName) {
        ClientServiceManager.get().stopService(componentName);
    }

    @Override
    public void restartJobService(String selfId) throws RemoteException {
        if (TextUtils.isEmpty(selfId)) {
            Log.i(TAG, "restartJobService: empty selfId");
            return;
        }
        Log.i(TAG, "restartJobService: selfId=" + selfId);
        int separator = selfId.lastIndexOf('_');
        if (separator <= 0 || separator >= selfId.length() - 1) {
            Log.i(TAG, "restartJobService: malformed selfId, skip re-schedule");
            return;
        }
        String processName = selfId.substring(0, separator);
        try {
            int jobId = Integer.parseInt(selfId.substring(separator + 1));
            JobInfo jobInfo = BJobManager.get().getPendingJob(processName, jobId);
            Log.i(TAG, "restartJobService: processName=" + processName + ", jobId=" + jobId
                    + ", pendingJob=" + (jobInfo != null));
            if (jobInfo != null) {
                BJobManager.get().schedule(jobInfo);
            }
        } catch (NumberFormatException ignored) {
            Log.i(TAG, "restartJobService: malformed selfId, ignore: " + selfId);
        }
    }

    @Override
    public IBinder acquireContentProviderClient(ProviderInfo providerInfo) throws RemoteException {
        if (!isInit()) {
            bindApplication(BClient.getClient().clientConfig.packageName, BClient.getClient().clientConfig.processName);
        }
        ContentProviderClient contentProviderClient = ProcessCore.getInstance().getContext()
                .getContentResolver().acquireContentProviderClient(providerInfo.authority);

        IInterface iInterface = mirror.android.content.ContentProviderClient.mContentProvider
                .get(contentProviderClient);
        if (iInterface == null)
            return null;
        IInterface proxyIInterface = new ContentProviderStub().wrapper(iInterface,
                ProcessCore.getInstance().getHostPackageName());
        return proxyIInterface.asBinder();
    }

    @Override
    public IBinder peekService(Intent intent) {
        return ClientServiceManager.get().peekService(intent);
    }

    @Override
    public void finishActivity(final IBinder token) {
        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                // ActivityThread.mActivities is a mirror RefObject field: keep the m* prefix
                // (AGENTS.md java naming rule 5). Only the local variable follows camelCase.
                Map<IBinder, Object> activities = ActivityThread.mActivities.get(BClient.mainThread());
                if (activities.isEmpty())
                    return;
                Object clientRecord = activities.get(token);
                if (clientRecord == null)
                    return;
                Activity activity = ActivityThread.ActivityClientRecord.activity.get(clientRecord);

                while (activity.getParent() != null) {
                    activity = activity.getParent();
                }

                int resultCode = mirror.android.app.Activity.mResultCode.get(activity);
                Intent resultData = mirror.android.app.Activity.mResultData.get(activity);
                ActivityManagerCompat.finishActivity(token, resultCode, resultData);
                mirror.android.app.Activity.mFinished.set(activity, true);
            }
        });
    }

    @Override
    public boolean handleNewIntent(final IBinder token, final Intent intent) {
        // The server asks us to hand the intent to an existing activity. If that activity is gone
        // (destroyed without the server noticing), posting here would silently swallow the launch
        // and the caller's click would do nothing at all. Tell the server instead so it can start
        // a fresh INSTANCE.
        if (token == null || !isActivityAlive(token)) {
            Log.w(TAG, "handleNewIntent: no live activity for the token, let the server start again");
            return false;
        }
        mainHandler.post(new Runnable() {
            @Override
            public void run() {
                Intent newIntent;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.LOLLIPOP_MR1) {
                    newIntent = ReferrerIntent.ctor.newInstance(intent, ProcessCore.getInstance().getHostPackageName());
                } else {
                    newIntent = intent;
                }
                if (ActivityThread.performNewIntents != null) {
                    ActivityThread.performNewIntents.call(
                            BClient.mainThread(),
                            token,
                            Collections.singletonList(newIntent));
                } else if (ActivityThreadNMR1.performNewIntents != null) {
                    ActivityThreadNMR1.performNewIntents.call(
                            BClient.mainThread(),
                            token,
                            Collections.singletonList(newIntent),
                            true);
                } else if (ActivityThreadQ.handleNewIntent != null) {
                    ActivityThreadQ.handleNewIntent.call(BClient.mainThread(), token,
                            Collections.singletonList(newIntent));
                }
            }
        });
        return true;
    }

    /**
     * Checks ActivityThread's own record table for the token. A record is removed once the activity
     * is destroyed, which is exactly the state that used to make the server deliver intents into
     * the void.
     */
    private static boolean isActivityAlive(IBinder token) {
        try {
            // ActivityThread.mActivities is a mirror RefObject field: keep the m* prefix
            // (AGENTS.md java naming rule 5). Only the local variable follows camelCase.
            Map<IBinder, Object> activities = ActivityThread.mActivities.get(BClient.mainThread());
            if (activities == null) {
                // Unknown environment: keep the previous behaviour instead of breaking launches.
                return true;
            }
            synchronized (activities) {
                return activities.containsKey(token);
            }
        } catch (Throwable e) {
            Log.w(TAG, "isActivityAlive: unable to inspect ActivityThread records", e);
            return true;
        }
    }

    // =============================
    // Getter
    // =============================
    public static class AppBindData {
        int vpid;
        String processName;
        ApplicationInfo appInfo;
        List<ProviderInfo> providers;
        Object info;
    }

    public static synchronized ClientConfig getClientConfig() {
        return getClient().clientConfig;
    }

    public static List<ProviderInfo> getProviders() {
        return getClient().providers;
    }

    public static String getVProcessName() {
        if (getClient().clientConfig != null) {
            return getClient().clientConfig.processName;
        } else if (getClient().boundApplication != null) {
            return getClient().boundApplication.processName;
        } else {
            return null;
        }
    }

    public static String getVPackageName() {
        if (getClient().clientConfig != null) {
            return getClient().clientConfig.packageName;
        } else if (getClient().initialApplication != null) {
            return getClient().initialApplication.getPackageName();
        } else {
            return null;
        }
    }

    public static Application getApplication() {
        return getClient().initialApplication;
    }

    public static int getVpid() {
        return getClient().clientConfig == null ? -1 : getClient().clientConfig.vpid;
    }

    /** 父进程的 vpid；虚拟应用主进程为 -1。 */
    public static int getParentVpid() {
        return getClient().clientConfig == null ? -1 : getClient().clientConfig.parentVpid;
    }

    public static int getVuid() {
        return getClient().clientConfig == null ? 10000 : getClient().clientConfig.vuid;
    }

    public static int getUserId() {
        return getClient().clientConfig == null ? 0 : getClient().clientConfig.userId;
    }

    public static Object mainThread() {
        return ActivityThread.currentActivityThread.call();
    }

    // ===============TEMP==================
    @Override
    public void scheduleReceiver(ReceiverData data) throws RemoteException {
        if (!isInit()) {
            bindApplication();
        }
        mainHandler.post(() -> {
            BroadcastReceiver receiver = null;
            Intent intent = data.intent;
            ActivityInfo activityInfo = data.activityInfo;
            BroadcastReceiver.PendingResult pendingResult = data.data.build();

            try {
                Context baseContext = initialApplication.getBaseContext();
                ClassLoader classLoader = baseContext.getClassLoader();
                intent.setExtrasClassLoader(classLoader);

                receiver = (BroadcastReceiver) classLoader.loadClass(activityInfo.name).newInstance();

                // 使用 Mirror 框架设置 PendingResult
                // 注意：Mirror 框架中 BroadcastReceiver 类的结构
                // 需要根据实际的 mirror 类结构调整
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    // Android 12+ 使用 PendingResultM
                    mirror.android.content.BroadcastReceiver.PendingResultM.mToken.set(pendingResult,
                            mirror.android.content.BroadcastReceiver.PendingResultM.mToken.get(pendingResult));
                } else {
                    // 低版本使用 PendingResult
                    mirror.android.content.BroadcastReceiver.setPendingResult.call(receiver, pendingResult);
                }

                receiver.onReceive(baseContext, intent);

                // 获取并完成 PendingResult
                BroadcastReceiver.PendingResult finish;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    finish = (BroadcastReceiver.PendingResult) mirror.android.content.BroadcastReceiver.getPendingResult
                            .call(receiver);
                } else {
                    finish = (BroadcastReceiver.PendingResult) mirror.android.content.BroadcastReceiver.getPendingResult
                            .call(receiver);
                }

                if (finish != null) {
                    finish.finish();
                }

                // 通知服务端广播完成
                BActivityManager.get().finishBroadcast(data.data);

            } catch (Throwable throwable) {
                throwable.printStackTrace();
                Slog.e(TAG, "Error receiving broadcast " + intent + " in " + receiver);
            }
        });
    }
}
