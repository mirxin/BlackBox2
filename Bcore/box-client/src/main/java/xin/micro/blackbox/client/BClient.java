package xin.micro.blackbox.client;

import android.app.Activity;
import android.app.Application;
import android.app.Instrumentation;
import android.app.Service;
import android.content.pm.ActivityInfo;
import android.app.job.JobService;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.ContentProviderClient;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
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

import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.security.Security;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Map;

import mirror.android.app.ActivityManagerNative;
import mirror.android.app.ActivityThread;
import mirror.android.app.ActivityThreadNMR1;
import mirror.android.app.ActivityThreadQ;
import mirror.android.app.ContextImpl;
import mirror.android.app.LoadedApk;
import mirror.android.security.net.config.NetworkSecurityConfigProvider;
import mirror.com.android.internal.content.ReferrerIntent;
import mirror.dalvik.system.VMRuntime;

import xin.micro.blackbox.client.VMCore;
import xin.micro.blackbox.client.hook.HookManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.hook.env.VirtualRuntime;
import xin.micro.blackbox.client.hook.fixer.ContextFixer;
import xin.micro.blackbox.client.hook.proxies.app.HCallbackStub;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.utils.AppCompatCompat;

import xin.micro.blackbox.client.hook.delegate.ActivityLifecycleDelegate;
import xin.micro.blackbox.client.hook.delegate.AppInstrumentation;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.am.ReceiverData;
import xin.micro.blackbox.utils.Slog;
import xin.micro.blackbox.utils.SystemLibraryCompat;
import xin.micro.blackbox.utils.compat.ActivityManagerCompat;
import xin.micro.blackbox.utils.compat.StrictModeCompat;
import xin.micro.blackbox.share.process.ProcessCore;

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

    private static BClient sBClient;
    private AppBindData mBoundApplication;
    private Application mInitialApplication;
    private ClientConfig clientConfig;
    private List<ProviderInfo> mProviders = new ArrayList<>();

    public static final int HANDLE_FINISH = 0;
    public static final int HANDLE_NEW_INTENT = 0;

    private final Handler mH = new Handler(Looper.getMainLooper());

    public void initProcess(ClientConfig clientConfig) {
        if (this.clientConfig != null) {
            // 该进程已被attach
            throw new RuntimeException("reject init process: " + clientConfig.processName + ", this process is : "
                    + this.clientConfig.processName);
        }
        this.clientConfig = clientConfig;

        Log.e(TAG, "EVENT: Client Init Process");

        VMCore.load();// wtf??? 这个应该不被加载的
        VMCore.setUserId(clientConfig.userId);
        VMCore.setInternalDirectoryPrefix(xin.micro.blackbox.BEnvironmentX.getVirtualRoot().getAbsolutePath());
        VMCore.setExternalDirectoryPrefix(xin.micro.blackbox.BEnvironmentX.getExternalVirtualRoot().getAbsolutePath());
        VMCore.initIORedirect();
    }

    public boolean isInit() {
        return mBoundApplication != null;
    }

    public Service createService(ServiceInfo serviceInfo) {
        if (!BClient.getClient().isInit()) {
            BClient.getClient().bindApplication(serviceInfo.packageName, serviceInfo.processName);
        }
        ClassLoader classLoader = LoadedApk.getClassLoader.call(mBoundApplication.info);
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
                    mInitialApplication,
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
        ClassLoader classLoader = LoadedApk.getClassLoader.call(mBoundApplication.info);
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
                    mInitialApplication,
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
        private Thread.UncaughtExceptionHandler mDefaultHandler;

        public static void create() {
            new CrashHandler();
        }

        public CrashHandler() {
            mDefaultHandler = Thread.getDefaultUncaughtExceptionHandler();
            Thread.setDefaultUncaughtExceptionHandler(this);
        }

        @Override
        public void uncaughtException(Thread t, Throwable e) {
            Thread.UncaughtExceptionHandler handler = ProcessCore.getInstance().getExceptionHandler();
            if (handler != null) {
                handler.uncaughtException(t, e);
            }
            mDefaultHandler.uncaughtException(t, e);
        }
    }

    public synchronized void handleBindApplication(String packageName, String processName) {
        Log.i("CoreApp", "EVENT: handleBindApplication");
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
        mProviders.addAll(Arrays.asList(packageInfo.providers));

        Object boundApplication = ActivityThread.mBoundApplication.get(BClient.mainThread());
        Context packageContext = createPackageContext(applicationInfo);
        Object loadedApk = ContextImpl.mPackageInfo.get(packageContext);
        LoadedApk.mSecurityViolation.set(loadedApk, false);
        // fix applicationInfo
        LoadedApk.mApplicationInfo.set(loadedApk, applicationInfo);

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
        bindData.providers = mProviders;

        try {
            ActivityThread.AppBindData.instrumentationName.set(boundApplication,
                    new ComponentName(bindData.appInfo.packageName, Instrumentation.class.getName()));
            ActivityThread.AppBindData.appInfo.set(boundApplication, bindData.appInfo);
            ActivityThread.AppBindData.info.set(boundApplication, bindData.info);
            ActivityThread.AppBindData.processName.set(boundApplication, bindData.processName);
            ActivityThread.AppBindData.providers.set(boundApplication, bindData.providers);

        } catch (Exception e) {

        }
        mBoundApplication = bindData;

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
                    Field mApplicationField = loadedApk.getClass().getDeclaredField("mApplication");
                    mApplicationField.setAccessible(true);
                    Object loadedApkApp = mApplicationField.get(loadedApk);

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

            mInitialApplication = application;
            ActivityThread.mInitialApplication.set(BClient.mainThread(), mInitialApplication);
            ContextFixer.fix((Context) ActivityThread.getSystemContext.call(BClient.mainThread()));
            ContextFixer.fix(mInitialApplication);
            installProviders(mInitialApplication, bindData.processName, bindData.providers);

            // [已停用] AppLifecycleCallback - beforeApplicationOnCreate
            // BlackBoxCore.get().getAppLifecycleCallback().beforeApplicationOnCreate(...)

            if (application == null) {

                throw new NullPointerException("application is null");
            }
            AppInstrumentation.get().callApplicationOnCreate(application);

            // [已停用] AppLifecycleCallback - afterApplicationOnCreate
            // BlackBoxCore.get().getAppLifecycleCallback().afterApplicationOnCreate(...)

            registerReceivers(mInitialApplication);
            application.registerActivityLifecycleCallbacks(new ActivityLifecycleDelegate());
            HookManager.get().checkEnv(HCallbackStub.class);
        } catch (Exception e) {

            e.printStackTrace();
            throw new RuntimeException("Unable to makeApplication", e);
        }
        VirtualRuntime.setupRuntime(bindData.processName, applicationInfo);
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
                        ActivityThread.installProvider(BClient.mainThread(), context, providerInfo, null);
                    }
                } catch (Throwable ignored) {
                }
            }
        } finally {
            Binder.restoreCallingIdentity(origId);
            ContentProviderDelegate.init();
        }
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
                    BroadcastReceiver broadcastReceiver = (BroadcastReceiver) mInitialApplication.getClassLoader()
                            .loadClass(resolve.activityInfo.name).newInstance();
                    mInitialApplication.registerReceiver(broadcastReceiver, resolve.filter);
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

    // todo unfinish
    @Override
    public void restartJobService(String selfId) throws RemoteException {

    }

    @Override
    public IBinder acquireContentProviderClient(ProviderInfo providerInfo) throws RemoteException {
        if (!isInit()) {
            bindApplication(BClient.getClientConfig().packageName, BClient.getClientConfig().processName);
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
        mH.post(new Runnable() {
            @Override
            public void run() {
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
    public void handleNewIntent(final IBinder token, final Intent intent) {
        mH.post(new Runnable() {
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

    public static BClient getClient() {
        if (sBClient == null) {
            synchronized (BClient.class) {
                if (sBClient == null) {
                    sBClient = new BClient();
                }
            }
        }
        return sBClient;
    }

    public static synchronized ClientConfig getClientConfig() {
        return getClient().clientConfig;
    }

    public static List<ProviderInfo> getProviders() {
        return getClient().mProviders;
    }

    public static String getVProcessName() {
        if (getClientConfig() != null) {
            return getClientConfig().processName;
        } else if (getClient().mBoundApplication != null) {
            return getClient().mBoundApplication.processName;
        } else {
            return null;
        }
    }

    public static String getVPackageName() {
        if (getClientConfig() != null) {
            return getClientConfig().packageName;
        } else if (getClient().mInitialApplication != null) {
            return getClient().mInitialApplication.getPackageName();
        } else {
            return null;
        }
    }

    public static Application getApplication() {
        return getClient().mInitialApplication;
    }

    public static int getVPid() {
        return getClientConfig() == null ? -1 : getClientConfig().vpid;
    }

    public static int getVUid() {
        return getClientConfig() == null ? 10000 : getClientConfig().vuid;
    }

    public static int getBaseVUid() {
        return getClientConfig() == null ? 10000 : getClientConfig().baseVUid;
    }

    public static int getUid() {
        return getClientConfig() == null ? -1 : getClientConfig().uid;
    }

    public static int getUserId() {
        return getClientConfig() == null ? 0 : getClientConfig().userId;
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
        mH.post(() -> {
            BroadcastReceiver mReceiver = null;
            Intent intent = data.intent;
            ActivityInfo activityInfo = data.activityInfo;
            BroadcastReceiver.PendingResult pendingResult = data.data.build();

            try {
                Context baseContext = mInitialApplication.getBaseContext();
                ClassLoader classLoader = baseContext.getClassLoader();
                intent.setExtrasClassLoader(classLoader);

                mReceiver = (BroadcastReceiver) classLoader.loadClass(activityInfo.name).newInstance();

                // 使用 Mirror 框架设置 PendingResult
                // 注意：Mirror 框架中 BroadcastReceiver 类的结构
                // 需要根据实际的 mirror 类结构调整
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    // Android 12+ 使用 PendingResultM
                    mirror.android.content.BroadcastReceiver.PendingResultM.mToken.set(pendingResult,
                            mirror.android.content.BroadcastReceiver.PendingResultM.mToken.get(pendingResult));
                } else {
                    // 低版本使用 PendingResult
                    mirror.android.content.BroadcastReceiver.setPendingResult.call(mReceiver, pendingResult);
                }

                mReceiver.onReceive(baseContext, intent);

                // 获取并完成 PendingResult
                BroadcastReceiver.PendingResult finish;
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
                    finish = (BroadcastReceiver.PendingResult) mirror.android.content.BroadcastReceiver.getPendingResult
                            .call(mReceiver);
                } else {
                    finish = (BroadcastReceiver.PendingResult) mirror.android.content.BroadcastReceiver.getPendingResult
                            .call(mReceiver);
                }

                if (finish != null) {
                    finish.finish();
                }

                // 通知服务端广播完成
                BActivityManager.get().finishBroadcast(data.data);

            } catch (Throwable throwable) {
                throwable.printStackTrace();
                Slog.e(TAG, "Error receiving broadcast " + intent + " in " + mReceiver);
            }
        });
    }
}
