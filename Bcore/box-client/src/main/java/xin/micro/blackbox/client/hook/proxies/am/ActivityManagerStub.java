package xin.micro.blackbox.client.hook.proxies.am;

import static android.content.pm.PackageManager.GET_META_DATA;

import android.app.ActivityManager;
import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.List;

import mirror.android.app.ActivityManagerNative;
import mirror.android.app.ActivityManagerOreo;
import mirror.android.content.ContentProviderNative;
import mirror.android.util.Singleton;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.StubManifest;
import xin.micro.blackbox.client.hook.ClassInvocationStub;
import xin.micro.blackbox.client.hook.InvocationBridgeBinder;
import xin.micro.blackbox.client.hook.MethodHook;
import xin.micro.blackbox.client.hook.base.AllFilesAccessPermissionHook;
import xin.micro.blackbox.client.hook.base.AutoResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceCallingPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceLastPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceSpecPkgMethodHook;
import xin.micro.blackbox.client.hook.base.ResultStaticMethodHook;
import xin.micro.blackbox.client.hook.base.StaticMethodHook;
import xin.micro.blackbox.client.hook.delegate.ContentProviderDelegate;
import xin.micro.blackbox.client.hook.delegate.ServiceConnectionStubX;
import xin.micro.blackbox.client.hook.env.ClientSystemEnv;
import xin.micro.blackbox.client.hook.proxies.context.providers.ContentProviderStub;
import xin.micro.blackbox.client.hook.provider.FileProviderHandler;
import xin.micro.blackbox.client.managers.BActivityManager;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.stub.StubActivity;
import xin.micro.blackbox.client.utils.MethodParameterUtils;
import xin.micro.blackbox.entity.ClientConfig;
import xin.micro.blackbox.entity.am.RunningAppProcessInfo;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.ComponentUtils;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.utils.compat.BuildCompat;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * Created by Milk on 3/30/21.
 * * ∧＿∧
 * (`･ω･∥
 * 丶　つ０
 * しーＪ
 * 此处无Bug
 */
public class ActivityManagerStub extends ClassInvocationStub {
    public static final String TAG = "ActivityManagerStub";

    @Override
    protected Object getWho() {
        Object iActivityManager = null;
        if (BuildCompat.isOreo()) {
            iActivityManager = ActivityManagerOreo.IActivityManagerSingleton.get();
        } else if (BuildCompat.isL()) {
            iActivityManager = ActivityManagerNative.gDefault.get();
        }
        return Singleton.get.call(iActivityManager);
    }

    @Override
    protected void inject(Object base, Object proxy) {
        Object iActivityManager = null;
        if (BuildCompat.isOreo()) {
            iActivityManager = ActivityManagerOreo.IActivityManagerSingleton.get();
        } else if (BuildCompat.isL()) {
            iActivityManager = ActivityManagerNative.gDefault.get();
        }
        Singleton.mInstance.set(iActivityManager, proxy);
    }

    /**
     * IActivityManager 会被访客的 native 库（JNI CallIntMethodV）直接调用，因此不能把
     * {@link java.lang.reflect.Proxy} 塞进 Singleton：代理类的 ArtMethod 用的是
     * java.lang.reflect.Proxy 的 dex cache，CheckJNI 取 shorty 时会索引到别的 dex 上
     * 并直接 abort。这里改为把真实的 {@code IActivityManager$Stub$Proxy}（dex 定义）
     * 暴露出去，所有 transaction 经 {@link InvocationBridgeBinder} 回到既有 Hook。
     */
    @Override
    protected Object createProxyInvocation(Object base) {
        try {
            if (base instanceof IInterface) {
                IBinder current = ((IInterface) base).asBinder();
                if (current instanceof InvocationBridgeBinder) {
                    // 重复注入：已经是我们自己的代理，直接复用，避免桥接套桥接。
                    return base;
                }
            }
            IBinder target = ((IInterface) base).asBinder();
            InvocationBridgeBinder bridge = new InvocationBridgeBinder(target, this, base);
            Class<?> stub = Class.forName("android.app.IActivityManager$Stub");
            Method asInterface;
            try {
                asInterface = stub.getMethod("asInterface", IBinder.class);
            } catch (NoSuchMethodException e) {
                asInterface = stub.getDeclaredMethod("asInterface", IBinder.class);
                asInterface.setAccessible(true);
            }
            Object proxy = asInterface.invoke(null, bridge);
            if (proxy != null) {
                Log.d(TAG, "install IActivityManager Stub$Proxy, descriptor=" + bridge.getDescriptor());
                return proxy;
            }
        } catch (Throwable t) {
            Log.e(TAG, "createProxyInvocation failed", t);
        }
        return super.createProxyInvocation(base);
    }

    @Override
    protected void onBindMethod() {
        addMethodHook(new GetContentProvider());
        addMethodHook(new StartService());
        addMethodHook(new StopService());
        addMethodHook(new BindService());
        addMethodHook(new BindIsolatedService());
        addMethodHook(new BindServiceInstance());
        addMethodHook(new UnbindService());
        addMethodHook(new GetRunningAppProcesses());
        addMethodHook(new GetIntentSender());
        addMethodHook(new GetIntentSenderWithFeature());
        addMethodHook(new BroadcastIntent());
        addMethodHook(new BroadcastIntentWithFeature());
        addMethodHook(new PublishService());
        addMethodHook(new PeekService());
        addMethodHook(new SendIntentSender());
        addMethodHook(new RegisterReceiverWithFeature());
        addMethodHook(new RegisterReceiver());
        addMethodHook(new UnregisterReceiver());
        addMethodHook(new GrantUriPermission());

        // Ported from VirtualBox ActivityManagerStub: the entries that do not need any manager
        // surface BlackBox's BActivityManager lacks.
        addMethodHook(new StaticMethodHook("setRequestedOrientation") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                try {
                    return super.hook(who, method, args);
                } catch (Throwable e) {
                    e.printStackTrace();
                }
                return 0;
            }
        });
        addMethodHook(new ResultStaticMethodHook("registerUidObserver", 0));
        addMethodHook(new ResultStaticMethodHook("unregisterUidObserver", 0));
        addMethodHook(new AutoResultStaticMethodHook("updateConfiguration"));
        addMethodHook(new ReplaceLastPkgMethodHook("getAppStartMode"));
        addMethodHook(new ReplaceCallingPkgMethodHook("setAppLockedVerifying"));
        addMethodHook(new ReplaceCallingPkgMethodHook("reportJunkFromApp"));
        addMethodHook(new StaticMethodHook("checkUriPermission") {
            @Override
            protected Object hook(Object who, Method method, Object[] args) throws Throwable {
                return PackageManager.PERMISSION_GRANTED;
            }
        });
        // 「所有文件访问」：ActivityManager.checkComponentPermission / checkUidPermission、
        // 以及 PermissionManager 的静态缓存未命中，最后都落到 IActivityManager 的这两个入口。
        // 只对 MANAGE_EXTERNAL_STORAGE 放行，其它权限保持原样。
        addMethodHook(new AllFilesAccessPermissionHook("checkPermission"));
        addMethodHook(new AllFilesAccessPermissionHook("checkPermissionForDevice"));
        if (BuildCompat.isR()) {
            addMethodHook(new ReplaceCallingPkgMethodHook("isTopActivityInFreeform"));
        }

        addMethodHook(new CommonStub.StartActivity());
        addMethodHook(new CommonStub.StartActivities());
        addMethodHook(new CommonStub.ActivityDestroyed());
        addMethodHook(new CommonStub.ActivityResumed());
        addMethodHook(new CommonStub.FinishActivity());
        addMethodHook(new CommonStub.GetCallingPackage());
        addMethodHook(new CommonStub.GetCallingActivity());
        addMethodHook(new CommonStub.GetTasks());
        addMethodHook(new CommonStub.SetTaskDescription());
        addMethodHook(new CommonStub.GetPackageForToken());
        addMethodHook(new CommonStub.StartNextMatchingActivity());

        // Ported from VirtualBox am/MethodProxies (simple, no manager surface needed)
        addMethodHook(new CommonStub.ShouldUpRecreateTask());
        addMethodHook(new CommonStub.GetPackageProcessState());
        addMethodHook(new CommonStub.IsUserRunning());
        addMethodHook(new CommonStub.GetCurrentUser());
        addMethodHook(new ReplaceSpecPkgMethodHook("handleIncomingUser", -1));
        addMethodHook(new ReplaceSpecPkgMethodHook("getPackageAskScreenCompat", 0));
        addMethodHook(new ReplaceSpecPkgMethodHook("setPackageAskScreenCompat", 0));
        addMethodHook(new ReplaceCallingPkgMethodHook("grantUriPermissionFromOwner"));
        addMethodHook(new ReplaceCallingPkgMethodHook("updateDeviceOwner"));
        addMethodHook(new ReplaceCallingPkgMethodHook("checkGrantUriPermission"));
        addMethodHook(new ReplaceCallingPkgMethodHook("getPersistedUriPermissions"));
        addMethodHook(new CommonStub.GetServices());
        addMethodHook(new GetPackageForIntentSender());
        addMethodHook(new GetUidForIntentSender());
        addMethodHook(new GetHistoricalProcessExitReasons());
    }

    static class GetContentProvider extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getContentProvider";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Exception {
            int authIndex = getAuthIndex();
            Object auth = args[authIndex];
            Object content = null;

            if (auth instanceof String) {
                if (StubManifest.isStub((String) auth)) {
                    return method.invoke(who, args);
                }

                if (BuildCompat.isQ()) {
                    args[1] = ProcessCore.getInstance().getHostPackageName();
                }

                if (auth.equals("settings") || auth.equals("media") || auth.equals("telephony")) {
                    content = method.invoke(who, args);
                    ContentProviderDelegate.update(content, (String) auth);
                    return content;
                } else {
                    Log.d(TAG, "hook getContentProvider: " + auth);

                    ProviderInfo providerInfo = BPackageManager.get().resolveContentProvider((String) auth, GET_META_DATA, BClient.getUserId());
                    if (providerInfo == null || !providerInfo.packageName.equals(BClient.getVPackageName())) {
                        Object invoke = method.invoke(who, args);
                        if (invoke != null) {
                            Object provider = Reflector.with(invoke)
                                    .field("provider")
                                    .get();
                            if (provider != null && !(provider instanceof Proxy)) {
                                Reflector.with(invoke)
                                        .field("provider")
                                        .set(new ContentProviderStub().wrapper((IInterface) provider, ProcessCore.getInstance().getHostPackageName()));
                            }
                        }
                        return invoke;
                    }

                    IBinder providerBinder = null;
                    if (BClient.getVpid() != -1) {
                        ClientConfig clientConfig = BActivityManager.get().initProcess(providerInfo.packageName, providerInfo.processName, BClient.getUserId());
                        if (clientConfig.vpid != BClient.getVpid()) {
                            providerBinder = BActivityManager.get().acquireContentProviderClient(providerInfo);
                        }
                        args[authIndex] = StubManifest.getStubAuthorities(clientConfig.vpid);
                        args[getUserIndex()] = 0;
                    }
                    content = method.invoke(who, args);

                    Reflector.with(content)
                            .field("info")
                            .set(providerInfo);

                    if (providerBinder != null) {
                        Reflector.with(content)
                                .field("provider")
                                .set(ContentProviderNative.asInterface.call(providerBinder));
                    }
                }

                return content;
            }
            return method.invoke(who, args);
        }

        private int getAuthIndex() {
            // 10.0
            if (BuildCompat.isQ()) {
                return 2;
            } else {
                return 1;
            }
        }

        private int getUserIndex() {
            return getAuthIndex() + 1;
        }
    }

    static class StartService extends MethodHook {

        @Override
        protected String getMethodName() {
            return "startService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Intent intent = (Intent) args[1];
            String resolvedType = (String) args[2];
            ResolveInfo resolveInfo = BPackageManager.get().resolveService(intent, 0, resolvedType, BClient.getUserId());
            if (resolveInfo == null) {
                return method.invoke(who, args);
            }
            return BActivityManager.get().startService(intent, resolvedType,false, BClient.getUserId());
        }
    }

    static class StopService extends MethodHook {
        @Override
        protected String getMethodName() {
            return "stopService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Intent intent = (Intent) args[1];
            String resolvedType = (String) args[2];
            return BActivityManager.get().stopService(intent, resolvedType, BClient.getUserId());
        }
    }

    static class BindService extends MethodHook {
        @Override
        protected String getMethodName() {
            return "bindService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            Intent intent = (Intent) args[2];
            String resolvedType = (String) args[3];
            IServiceConnection connection = (IServiceConnection) args[4];
            // 暂不支持gms
            if (ComponentUtils.isGmsService(intent)) {
                return 0;
            }

            // “开放”系统包（WebView / Camera / android ...）的服务是真实系统服务，
            // 必须原样交给真实 system AMS 绑定，不能再经过 BlackBox 服务端。
            //
            // 旧实现把这条路径也转发给 :black 做 resolve，于是有两个致命问题：
            //  1. :black 一旦被 Cached Apps Freezer 冻结，转发立即以
            //     "Transaction failed because process frozen" -> DeadObjectException
            //     结束，方法只能返回 0，绑定被丢弃。Chromium 的
            //     ChildProcessConnection 正好走 bindIsolatedService 绑定 WebView 沙箱
            //     子进程，于是日志被 "ChildProcessConnection.start failed, trying again"
            //     刷屏，WebView renderer 永远起不来；
            //  2. 即使 :black 活着，这类服务在虚拟 PM 里也解析不出 stub 目标，转发
            //     只是白白多一次跨进程往返，还会用 ServiceConnectionStubX 把原始
            //     IServiceConnection 包一层，真实 AMS 收到非原生连接对象时容易失败。
            //
            // 因此这里短路为真实 AMS 调用：callingPackage 换成宿主包名（真实 AMS
            // 才能通过 uid 归属校验），其余参数（尤其是 instanceName）保持原样。
            // 注意这里绝不能走 BPackageManager.isInstalled() 之类的服务端调用，
            // 否则又会被冻结的 :black 拖死，失去短路的意义。
            if (isOpenSystemService(intent)) {
                replaceCallingPackage(args);
                return method.invoke(who, args);
            }

            ResolveInfo resolveInfo = BPackageManager.get().resolveService(intent, 0, resolvedType, BClient.getUserId());
            if (resolveInfo != null) {
                Intent proxyIntent = BActivityManager.get().bindService(intent,
                        connection == null ? null : connection.asBinder(),
                        resolvedType,
                        BClient.getUserId());
                if (connection != null) {
                    args[4] = ServiceConnectionStubX.createProxy(connection, intent);
                }
                if (proxyIntent != null) {
                    args[2] = proxyIntent;
                    return method.invoke(who, args);
                }
            }
            return 0;
        }

        /**
         * 是否是“开放”系统包（WebView / Camera / android ...）的服务绑定。
         *
         * <p>既看显式 ComponentName，也看 {@code Intent#setPackage()} 指定的包，
         * 避免隐式 Intent 漏判。</p>
         */
        protected static boolean isOpenSystemService(Intent intent) {
            return intent != null
                    && (ClientSystemEnv.isOpenPackage(intent.getComponent())
                    || ClientSystemEnv.isOpenPackage(intent.getPackage()));
        }

        /**
         * 把真实 AMS 需要的 callingPackage 换成宿主包名。调用 package 参数的索引随
         * 签名版本不同（见各子类 override），但都在 resolvedType 之后、userId 之前。
         */
        protected void replaceCallingPackage(Object[] args) {
            // Q 起 bindService 才有 callingPackage 参数（index 6），更早的版本没有。
            if (BuildCompat.isQ() && args.length > 6 && args[6] instanceof String) {
                args[6] = ProcessCore.getInstance().getHostPackageName();
            }
        }
    }

    // 10.0
    static class BindIsolatedService extends BindService {
        @Override
        protected String getMethodName() {
            return "bindIsolatedService";
        }

        @Override
        protected Object beforeHook(Object who, Method method, Object[] args) throws Throwable {
            // instanceName 只对“虚拟服务”清空：guest 服务不需要隔离实例。
            // 系统包的沙箱子进程（WebView renderer 就绑在 bindIsolatedService 上）
            // 恰恰依赖 instanceName 为每个 renderer 创建独立沙箱进程，清掉会让
            // renderer 无法创建 / 全部挤在同一个沙箱里。
            Intent intent = args.length > 2 && args[2] instanceof Intent ? (Intent) args[2] : null;
            if (!isOpenSystemService(intent)) {
                // instanceName
                args[6] = null;
            }
            return super.beforeHook(who, method, args);
        }

        @Override
        protected void replaceCallingPackage(Object[] args) {
            // bindIsolatedService: 0 caller, 1 token, 2 service, 3 resolvedType,
            // 4 connection, 5 flags, 6 instanceName, 7 callingPackage, 8 userId
            if (args.length > 7 && args[7] instanceof String) {
                args[7] = ProcessCore.getInstance().getHostPackageName();
            }
        }
    }

    // Android 14+
    static class BindServiceInstance extends BindService {
        @Override
        protected String getMethodName() {
            return "bindServiceInstance";
        }

        @Override
        protected Object beforeHook(Object who, Method method, Object[] args) throws Throwable {
            // callingPackage - use host package to pass UID ownership check
            args[7] = ProcessCore.getInstance().getHostPackageName();
            Intent intent = args.length > 2 && args[2] instanceof Intent ? (Intent) args[2] : null;
            if (!isOpenSystemService(intent)) {
                // instanceName：虚拟服务才清空，系统包的沙箱子进程必须保留
                args[6] = null;
            }
            return super.beforeHook(who, method, args);
        }

        @Override
        protected void replaceCallingPackage(Object[] args) {
            // bindServiceInstance 与 bindIsolatedService 参数布局一致
            if (args.length > 7 && args[7] instanceof String) {
                args[7] = ProcessCore.getInstance().getHostPackageName();
            }
        }
    }

    static class UnbindService extends MethodHook {
        @Override
        protected String getMethodName() {
            return "unbindService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            IServiceConnection iServiceConnection = (IServiceConnection) args[0];
            if (iServiceConnection == null) {
                return method.invoke(who, args);
            }
            BActivityManager.get().unbindService(iServiceConnection.asBinder(), BClient.getUserId());
            IServiceConnection delegate = ServiceConnectionStubX.getDelegate(iServiceConnection.asBinder());
            if (delegate != null) {
                args[0] = delegate;
            }
            return method.invoke(who, args);
        }
    }

    static class GetRunningAppProcesses extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getRunningAppProcesses";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // 让 guest 看到“自己这一组进程”的完整列表，且每个进程都换成 guest 进程名。
            //
            // QQ/MSF 就是靠这张表找同应用的兄弟进程：MSF 进程(:MSF)在连接建立时要回调
            // 主进程 com.tencent.mobileqq，并用调用方的 uid/pid 到这张表里校验来源。
            // 旧实现只把“当前 pid 自己”改名，于是从 MSF 进程看过去主进程仍然叫
            // xin.micro.blackboxa64:p0 —— MSF 判定“主进程不存在 / 调用方 uid 非法”
            //（QLog: isMainProcessExistWhenConnOpen:false、
            //  MSF_Alive_Log found invalid uid call 10205），
            // 主进程发来的 SSO/ECDH 请求因此永远不被受理，30s 后超时(code=1013)，
            // KernelECDHServlet 拿到空包 → EOFException → QQ 显示无网络。
            //
            // 服务端 BActivityManagerService#getRunningAppProcesses 本来就是正确实现
            // （按 package 取 BProcessManager 里该 guest 的所有进程并改名），这里直接用它。
            String guestPackage = BClient.getVPackageName();
            if (guestPackage != null && BClient.getClientConfig() != null) {
                RunningAppProcessInfo processInfo =
                        BActivityManager.get().getRunningAppProcesses(guestPackage);
                if (processInfo != null && processInfo.appProcessInfoList != null
                        && !processInfo.appProcessInfoList.isEmpty()) {
                    return new ArrayList<>(processInfo.appProcessInfoList);
                }
            }
            // 服务端不可用时的兜底：保留旧的“至少把当前进程改名”的行为。
            List<ActivityManager.RunningAppProcessInfo> invoke = (List<ActivityManager.RunningAppProcessInfo>) method.invoke(who, args);
            if (invoke == null || BClient.getClientConfig() == null)
                return null;
            boolean findSelf = false;
            for (ActivityManager.RunningAppProcessInfo runningAppProcessInfo : invoke) {
                if (runningAppProcessInfo.pid == Process.myPid()) {
                    runningAppProcessInfo.processName = BClient.getVProcessName();
                    findSelf = true;
                }
            }
            if (!findSelf) {
                invoke.add(new ActivityManager.RunningAppProcessInfo(BClient.getVProcessName(), Process.myPid(), new String[]{BClient.getVPackageName()}));
            }
            return invoke;
        }
    }

    static class GetIntentSender extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getIntentSender";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            
                    // Log.d(TAG, "hook gGGGGGGGGGGGGGGG");

            MethodParameterUtils.replaceFirstAppPkg(args);
            Intent[] intents = (Intent[]) args[getIntentsIndex()];

            // Fix PendingIntent flags for compatibility with low targetSdk apps
            int flagsIndex = getIntentsIndex() + 2; // flags is 2 positions after intents
            if (args.length > flagsIndex && args[flagsIndex] instanceof Integer) {
                int flags = (int) args[flagsIndex];
                // Check if FLAG_IMMUTABLE or FLAG_MUTABLE is set
                if ((flags & 0x06000000) == 0) {
                    // Neither is set, add FLAG_IMMUTABLE (0x04000000)
                    flags |= 0x04000000;
                    args[flagsIndex] = flags;
                }
            }

            // todo
            for (int i = 0; i < intents.length; i++) {
                Intent intent = intents[i];
                // PendingIntent 里的 intent 会被真实 ATMS 长期持有，发送时同样要对
                // 它做 URI 授权检查。这里先换掉访客 provider 的 URI，否则「造一个分享用的
                // PendingIntent」这一步不崩，等到真正 send 时照样 SecurityException。
                intents[i] = FileProviderHandler.sanitizeIntent(intent);
                intents[i].setComponent(new ComponentName(ProcessCore.getInstance().getHostPackageName(), StubActivity.P0.class.getName()));
            }
            Object result = method.invoke(who, args);
            // Ported from VirtualBox: remember the creator so getPackageForIntentSender()/
            // getUidForIntentSender() report the vapp instead of the host.
            if (result instanceof IInterface) {
                try {
                    BActivityManager.get().recordIntentSender(((IInterface) result).asBinder(),
                            BClient.getVPackageName(), BClient.getVuid());
                } catch (Throwable ignored) {
                    // best effort
                }
            }
            return result;
        }

        private int getIntentsIndex() {
            if (BuildCompat.isR()) {
                return 6;
            } else {
                return 5;
            }
        }
    }

    static class GetIntentSenderWithFeature extends GetIntentSender {
        @Override
        protected String getMethodName() {
            return "getIntentSenderWithFeature";
        }
    }

    static class BroadcastIntentWithFeature extends BroadcastIntent {
        @Override
        protected String getMethodName() {
            return "broadcastIntentWithFeature";
        }
    }

    static class BroadcastIntent extends MethodHook {

        @Override
        protected String getMethodName() {
            return "broadcastIntent";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            int intentIndex = getIntentIndex(args);
            Intent intent = (Intent) args[intentIndex];
            String resolvedType = (String) args[intentIndex + 1];
            Intent proxyIntent = BActivityManager.get().sendBroadcast(intent, resolvedType, BClient.getUserId());
            if (proxyIntent != null) {
                // 带 grant 标志的广播同样要经过系统 UriGrantsManagerService 的授权检查，
                // 访客 provider 的 URI 一样会被拒；这里对服务端造出来的 shadow 副本做转换
                // （不改访客原 intent，它后面可能还要复用）。
                args[intentIndex] = FileProviderHandler.sanitizeIntent(proxyIntent);
            }
            for (int i = 0; i < args.length; i++) {
                Object o = args[i];
                if (o instanceof String[]) {
                    args[i] = null;
                }
            }
            // 访客用 sendBroadcastAsUser(..., UserHandle) 指定 user 1 时，框架会拒绝
            // 跨用户广播并抛 SecurityException，访客再疯狂重试刷日志。
            // 这里把 userId 收敛到宿主用户，详见 replaceBroadcastUserId。
            MethodParameterUtils.replaceBroadcastUserId(args);
            return method.invoke(who, args);
        }

        int getIntentIndex(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                Object arg = args[i];
                if (arg instanceof Intent) {
                    return i;
                }
            }
            return 1;
        }
    }

    static class PublishService extends MethodHook {

        @Override
        protected String getMethodName() {
            return "publishService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return method.invoke(who, args);
        }
    }

    static class PeekService extends MethodHook {

        @Override
        protected String getMethodName() {
            return "peekService";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            MethodParameterUtils.replaceLastAppPkg(args);
            Intent intent = (Intent) args[0];
            String resolvedType = (String) args[1];
            IBinder peek = BActivityManager.get().peekService(intent, resolvedType, BClient.getUserId());
            return peek;
        }
    }

    // todo
    static class SendIntentSender extends MethodHook {

        @Override
        protected String getMethodName() {
            return "sendIntentSender";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            return 0;
        }
    }

    static class RegisterReceiver extends MethodHook {

        @Override
        protected String getMethodName() {
            return "registerReceiver";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            MethodParameterUtils.replaceFirstAppPkg(args);
            if (args != null && args.length > 4) {
                args[4] = null;
            }
            return method.invoke(who, args);
        }
    }

    static class UnregisterReceiver extends MethodHook {

        @Override
        protected String getMethodName() {
            return "unregisterReceiver";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            try {
                return method.invoke(who, args);
            } catch (IllegalArgumentException e) {
                // Some guest apps register receivers through the host-side proxy layer and then
                // destroy the activity in a different lifecycle phase. The framework can legally
                // report "Receiver not registered" in that case, but the guest should not crash or
                // produce a leaked-receiver warning from the host side because the original
                // registration never fully survived the virtualization layer.
                return null;
            }
        }
    }

    static class GrantUriPermission extends MethodHook {

        @Override
        protected String getMethodName() {
            return "grantUriPermission";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            MethodParameterUtils.replaceLastUserId(args);
            replaceGuestUri(args);
            return method.invoke(who, args);
        }

        /**
         * 把 {@code grantUriPermission} 的目标 URI 换成宿主 FileProvider 的 URI。
         *
         * <p>访客主动给别的应用授权（{@code Context#grantUriPermission}）时，UR 的
         * authority 属于访客自己的 provider，真实系统只会回答「你（宿主）不是这个
         * authority 的 owner」并抛 SecurityException。换成宿主 URI 后授权才落在
         * 真正会收到这次访问的那个 provider 上。</p>
         */
        private void replaceGuestUri(Object[] args) {
            for (int i = 0; i < args.length; i++) {
                if (args[i] instanceof Uri) {
                    Uri converted = FileProviderHandler.convertGuestUri(
                            BClient.getApplication(), (Uri) args[i]);
                    if (converted != null) {
                        args[i] = converted;
                    }
                    return;
                }
            }
        }
    }

    static class RegisterReceiverWithFeature extends MethodHook {
        @Override
        protected String getMethodName() {
            return "registerReceiverWithFeature";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            // registerReceiverWithFeature 也需要把 guest 包名替换成宿主包名，
            // 否则 AMS 会看到“访客包名在宿主进程中注册”，触发 SecurityException。
            MethodParameterUtils.replaceFirstAppPkg(args);
            // flags is args[8], set to RECEIVER_NOT_EXPORTED if 0
            if (args.length >= 9 && args[8] instanceof Integer && ((Integer) args[8]) == 0) {
                args[8] = 2; // RECEIVER_NOT_EXPORTED
            }
            MethodParameterUtils.replaceLastUserId(args);
            return method.invoke(who, args);
        }
    }

    /** Ported from VirtualBox {@code am/MethodProxies.GetPackageForIntentSender}. */
    static class GetPackageForIntentSender extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getPackageForIntentSender";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[0] instanceof IInterface) {
                String pkg = BActivityManager.get()
                        .getPackageForIntentSender(((IInterface) args[0]).asBinder());
                if (pkg != null) {
                    return pkg;
                }
            }
            return method.invoke(who, args);
        }
    }

    /** Ported from VirtualBox (getUidForIntentSender). */
    static class GetUidForIntentSender extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getUidForIntentSender";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            if (args != null && args.length > 0 && args[0] instanceof IInterface) {
                int uid = BActivityManager.get()
                        .getUidForIntentSender(((IInterface) args[0]).asBinder());
                if (uid != -1) {
                    return uid;
                }
            }
            return method.invoke(who, args);
        }
    }

    /**
     * 访客调用 {@code ActivityManager.getHistoricalProcessExitReasons()} 时，进程 uid 属于宿主，
     * 而查询目标却是访客包名，AMS 的 {@code enforceDumpPermissionForPackage} 会把它当成
     * “普通应用查询别人的退出记录”，因缺少 {@code android.permission.DUMP} 抛
     * SecurityException（日志里 VA-Android17Diagnostics 的
     * "Failed to persist historical process exit snapshot" 就是它）。
     *
     * <p>虚拟容器里给访客伪造“历史退出原因”没有意义，也拿不到真实数据，直接在本地返回空
     * 列表：既绕开权限检查，也避免把宿主的进程退出记录泄漏给访客。binder 层返回类型按需
     * 适配 {@code ParceledListSlice} 或 {@code List}。</p>
     */
    static class GetHistoricalProcessExitReasons extends MethodHook {
        @Override
        protected String getMethodName() {
            return "getHistoricalProcessExitReasons";
        }

        @Override
        protected Object hook(Object who, Method method, Object[] args) throws Throwable {
            List<Object> empty = new ArrayList<>();
            if (ParceledListSliceCompat.isReturnParceledListSlice(method)) {
                return ParceledListSliceCompat.create(empty);
            }
            return empty;
        }
    }
}
