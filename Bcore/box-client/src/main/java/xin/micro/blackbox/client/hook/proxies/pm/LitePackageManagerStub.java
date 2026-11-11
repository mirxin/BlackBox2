package xin.micro.blackbox.client.hook.proxies.pm;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.os.IBinder;
import android.os.IInterface;
import android.os.Process;
import android.util.Log;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

import mirror.android.app.ActivityThread;
import mirror.android.app.ContextImpl;
import xin.micro.blackbox.client.BClient;
import xin.micro.blackbox.client.hook.BinderInvocationStubX;
import xin.micro.blackbox.client.hook.BinderMethodHook;
import xin.micro.blackbox.client.hook.base.ReplaceBinderHooks;
import xin.micro.blackbox.client.managers.BPackageManager;
import xin.micro.blackbox.client.utils.AllFilesAccess;
import xin.micro.blackbox.share.process.ProcessCore;
import xin.micro.blackbox.utils.Reflector;
import xin.micro.blackbox.utils.compat.ParceledListSliceCompat;

/**
 * {@code IPackageManager} 的客户端代理 —— 虚拟空间里「我装了哪些应用」的唯一数据来源。
 *
 * <p>虚拟应用既不在 {@code /data/app}、也不在系统 PMS 的包表里，所有
 * {@code getPackageInfo} / {@code getApplicationInfo} / {@code getActivityInfo} /
 * {@code getInstalledPackages} 查询都必须先问服务端 {@code BPackageManagerService}
 * （进程 {@code :black}），问不到再交还真实系统服务，这样访客既能看见自己，也能看见宿主与
 * 系统应用。</p>
 *
 * <h3>本次维护修掉的问题</h3>
 *
 * <ol>
 *   <li><b>组件级查询全部失效（最关键）</b>：{@code getActivityInfo} /
 *       {@code getServiceInfo} / {@code getReceiverInfo} / {@code getProviderInfo} 的参数是
 *       {@code ComponentName}，而旧基类按「裸 {@code createFromParcel}」读，没有跳过 AIDL 的
 *       presence int，参数整体错位 4 字节 → 末尾校验失败 → 静默退化成转发给真实 PMS →
 *       访客查自己的组件永远是 {@code NameNotFoundException}。这就是「pm 无法正常获取虚拟空间
 *       内已安装的应用」的主因。参数解码已统一到 {@link xin.micro.blackbox.client.hook.AidlParcelCodec}。</li>
 *   <li><b>{@code getNameForUid} 返回乱码</b>：它原与 {@code getPackagesForUid} 共用同一个
 *       「返回 {@code String[]}」的 hook，而 {@code getNameForUid} 声明返回 {@code String}；
 *       按声明类型回写时 {@code String[]} 被 {@code String.valueOf()} 成
 *       {@code "[Ljava.lang.String;@1f2a"}。访客任何一次
 *       {@code PackageManager.getNameForUid()} 都拿到垃圾字符串。两者已拆分。</li>
 *   <li><b>装着的应用列表被「顶掉」</b>：{@code getInstalledPackages} /
 *       {@code getInstalledApplications} 直接返回虚拟包列表，宿主与系统应用全被抹掉；而
 *       {@code queryIntentActivities} 走的是合并 —— 同一客户端里两者数量自相矛盾，应用列表
 *       页、分享面板会直接残缺或空掉。现在二者都按「虚拟 + 真实」合并去重。</li>
 *   <li><b>缺失的 stub</b>：补上 {@code getAllPackages} / {@code getPackagesForUid} /
 *       {@code getNamesForUids} / {@code getComponentEnabledSetting} /
 *       {@code getApplicationEnabledSetting} / {@code getInstallSourceInfo} /
 *       {@code getPackageInfoVersioned} / {@code getPackagesHoldingPermissions} /
 *       {@code queryIntentServices} / {@code queryIntentContentProviders} /
 *       {@code checkSignatures} / {@code getTargetSdkVersion} 等。缺一个就会带着访客包名落到
 *       真实 PMS：要么 {@code NameNotFoundException}，要么
 *       {@code SecurityException: Package <guest> does not belong to uid <host>}，
 *       后者在 Android 16 上会直接杀掉访客进程。</li>
 *   <li><b>热路径开销</b>：{@code BPackageManager.isInstalled()} 是<b>跨进程</b>调用，而
 *       {@code MethodParameterUtils.replaceFirstAppPkg()} 对每个 String 参数都要问一次
 *       「这包装了吗」。{@code queryIntentActivities} 一次能带十几个 String 参数、每秒几十次，
 *       等于每秒几百次 binder 往返。现在 {@code BPackageManager.isInstalled} 在本进程内带
 *       「包名 + userId」的正/负结果缓存，并在安装、卸载、服务端 binder 换代时整体失效。</li>
 * </ol>
 *
 * <p>约定：所有 hook 在「服务端没有答案」时返回 {@code null} 走真实系统服务，
 * 绝不把 {@code null} 当成「包不存在」——后者会让访客看到自己的依赖包全部消失。</p>
 */
public class LitePackageManagerStub extends BinderInvocationStubX {
    public static final String TAG = "PackageManagerStub";

    private static final String SERVICE_NAME = "package";

    /** 未 hook 之前的 {@code IPackageManager}（SearchManagerStub 等要拿它判断「真实存在」）。 */
    private static IInterface sOriginalPackageManager;

    public LitePackageManagerStub() {
        super(ActivityThread.sPackageManager.get(), "android.content.pm.IPackageManager$Stub");
        // 必须在这里抓：injectHook() 之后 sPackageManager 里已经是我们的代理了。
        sOriginalPackageManager = ActivityThread.sPackageManager.get();
    }

    public static IInterface getOriginalPackageManager() {
        return sOriginalPackageManager;
    }

    // ---------------------------------------------------------------- 注入

    @Override
    public void injectHook() {
        super.injectHook();
        try {
            // 暴露给系统的是 dex 定义的真实 IPackageManager$Stub$Proxy，而不是
            // java.lang.reflect.Proxy —— 后者一旦被 JNI 调到就会触发 CheckJNI abort
            // （知识库 §3.3）。BinderProxy 只是外壳，所有 transact 仍回到 hook 表。
            IInterface exposed = asPackageManagerInterface();
            replaceSystemService(SERVICE_NAME, getMarshallingBinder());
            if (exposed != null) {
                ActivityThread.sPackageManager.set(exposed);
                replaceContextPackageManager(exposed);
            }
            bindHooks();
        } catch (Throwable e) {
            Log.e(TAG, "Failed to inject PackageManager hook", e);
        }
    }

    /**
     * {@code ActivityThread.getPackageManager()} 的返回值会被 {@code ApplicationPackageManager}
     * 与 {@code LoadedApk} 长期持有。这里返回
     * {@code IPackageManager$Stub.asInterface(BinderProxy)} 得到的真实代理类，避免把
     * reflect.Proxy 交给 native（见知识库 §3.3）。
     */
    private IInterface asPackageManagerInterface() {
        try {
            Class<?> stub = Class.forName("android.content.pm.IPackageManager$Stub");
            Method asInterface;
            try {
                asInterface = stub.getMethod("asInterface", IBinder.class);
            } catch (NoSuchMethodException e) {
                asInterface = stub.getDeclaredMethod("asInterface", IBinder.class);
                asInterface.setAccessible(true);
            }
            Object proxy = asInterface.invoke(null, getMarshallingBinder());
            if (proxy instanceof IInterface) {
                return (IInterface) proxy;
            }
        } catch (Throwable t) {
            Log.w(TAG, "cannot build IPackageManager$Stub$Proxy, keep the interface proxy", t);
        }
        return proxyIInterface;
    }

    /**
     * 替换进程里已经缓存好的 {@code ApplicationPackageManager#mPM}。
     *
     * <p>只改 {@code ActivityThread.sPackageManager} 不够：{@code ContextImpl} 把第一次
     * {@code getPackageManager()} 的结果缓存在 {@code mPackageManager}，而
     * {@code ApplicationPackageManager} 又把 {@code IPackageManager} 缓存在 {@code mPM}。
     * 进程早期取过一次 {@code getPackageManager()}（几乎所有 App 在
     * {@code attachBaseContext} 阶段就取过），后面所有调用都会绕开 hook。</p>
     */
    private void replaceContextPackageManager(IInterface exposed) {
        if (ContextImpl.mPackageManager == null) {
            return;
        }
        try {
            Object systemContext = ActivityThread.getSystemContext.call(BClient.mainThread());
            if (systemContext == null) {
                return;
            }
            PackageManager packageManager = ContextImpl.mPackageManager.get(systemContext);
            if (packageManager == null) {
                // 还没创建过：主动触发一次，让它基于我们已替换过的
                // ActivityThread.sPackageManager 构造，天然就是 hook 后的实例。
                try {
                    systemContext.getClass().getMethod("getPackageManager").invoke(systemContext);
                } catch (Throwable ignored) {
                    // 隐藏实现不可见时尽力而为
                }
                packageManager = ContextImpl.mPackageManager.get(systemContext);
            }
            if (packageManager != null) {
                setApplicationPackageManagerField(packageManager, exposed);
            }
        } catch (Throwable t) {
            Log.w(TAG, "cannot replace the system context PackageManager", t);
        }
    }

    private static void setApplicationPackageManagerField(PackageManager packageManager,
                                                          IInterface exposed) {
        try {
            Reflector.on("android.app.ApplicationPackageManager")
                    .field("mPM")
                    .set(packageManager, exposed);
        } catch (Throwable ignored) {
            // 隐藏字段不可见：不影响 ServiceManager / ActivityThread 两条主路径
        }
    }

    // ---------------------------------------------------------------- hook 注册

    private void bindHooks() {
        bindQueryHooks();
        bindDenialHooks();
        bindRewriteHooks();
        bindEnumerationHooks();
        bindSignatureHooks();
    }

    /** 「先问服务端，没有就交给真实 PMS」这一族。 */
    private void bindQueryHooks() {
        addMethodHook("getPackageInfo", new PackageInfoHook());
        addMethodHook("getPackageInfoVersioned", new VersionedPackageInfoHook());
        addMethodHook("getApplicationInfo", new ApplicationInfoHook());
        addMethodHook("getActivityInfo", new ComponentInfoHook(ComponentKind.ACTIVITY));
        addMethodHook("getServiceInfo", new ComponentInfoHook(ComponentKind.SERVICE));
        addMethodHook("getReceiverInfo", new ComponentInfoHook(ComponentKind.RECEIVER));
        addMethodHook("getProviderInfo", new ComponentInfoHook(ComponentKind.PROVIDER));
        addMethodHook("resolveIntent", new ResolveIntentHook());
        addMethodHook("resolveService", new ResolveServiceHook());
        addMethodHook("resolveContentProvider", new ResolveContentProviderHook());
        addMethodHook("queryContentProviders", new QueryContentProvidersHook());
        addMethodHook("getTargetSdkVersion", new TargetSdkVersionHook());
        addMethodHook("getPackagesHoldingPermissions", new PackagesHoldingPermissionsHook());
        addMethodHook("isPackageAvailable", new VirtualAppAvailableHook());
        addMethodHook("canForwardTo", new CanForwardToHook());
        // 共享库列表：虚拟包没有声明任何 shared library，真实服务对虚拟包名会抛
        // NameNotFoundException（Android 12+ 的 getSharedLibraries 带 packageName 参数）。
        // 必须用 VirtualOnlyHook：宿主 / 系统应用的共享库查询仍要真实结果，
        // 一律返回空切片会让 ShareTarget / 插件加载这类功能看不到系统库。
        addMethodHook("getSharedLibraries",
                new VirtualOnlyHook(ParceledListSliceCompat.create(Collections.emptyList()), true));
        addMethodHook("getDeclaredSharedLibraries",
                new VirtualOnlyHook(ParceledListSliceCompat.create(Collections.emptyList()), true));
        // 暂停 / 隔离 / 停止状态：虚拟包在真实 PMS 里不存在，查询会抛异常或返回 true
        // （"stopped" 会让启动器把应用判成已停用）。
        addMethodHook("isPackageStoppedForUser", new VirtualOnlyHook(Boolean.FALSE));
        addMethodHook("isPackageQuarantinedForUser", new VirtualOnlyHook(Boolean.FALSE));
        addMethodHook("isPackageSuspendedForUser", new VirtualOnlyHook(Boolean.FALSE));
        addMethodHook("getSuspendedPackageAppExtras", new VirtualOnlyHook(null, true));
        addMethodHook("getSuspendingPackage", new VirtualOnlyHook(null, true));
    }

    /**
     * 真实 PMS 上「必然抛权限 / 身份异常」的入口。
     *
     * <p>按守卫类型分流：{@code checkCallerIsSameApp(pkg)} 换包名就能过（
     * {@link ReplaceBinderHooks.ReplaceFirstPkg} 一族）；{@code checkCallerIsSystem()} 或
     * 只认 {@code MANAGE_*} 权限的换包名无用，只能拦下来给类型正确的默认值。混用会让访客在
     * 启动路径上被未捕获的 {@code SecurityException} 直接打死（见知识库 §3.5 的
     * NotificationManager 同类事故）。</p>
     */
    private void bindDenialHooks() {
        // --- 只读 + 守卫是 checkCallerIsSameApp：换包名即可通过 ---
        addMethodHook("shouldShowRequestPermissionRationale",
                new ReplaceBinderHooks.ReplaceFirstPkg());
        addMethodHook("canRequestPackageInstalls", new ReplaceBinderHooks.ReplaceFirstPkg());
        addMethodHook("getPackageGids", new ReplaceBinderHooks.ReplaceFirstPkg());

        // --- 会改状态的接口：绝不能把目标包名改写成宿主包名 ---
        //
        // 这三个方法的第一个参数是「要作用在谁身上」，不是 callingPackage：
        //   setPackageStoppedState(pkg, stopped, userId)   → 改写后会停用/启用宿主自己
        //   revokeRuntimePermission(pkg, perm, userId)     → 改写后会吊销宿主的运行时权限
        //   setApplicationEnabledSetting(pkg, state, ...)  → 改写后会禁用宿主应用
        // 都是不可逆的破坏性副作用。虚拟包在真实 PMS 里不存在，本来也无从「停用」，
        // 所以对虚拟包直接当成功（no-op）返回，其余包原样透传。
        addMethodHook("setPackageStoppedState", new NoOpForVirtualHook());
        addMethodHook("revokeRuntimePermission", new NoOpForVirtualHook());
        addMethodHook("setApplicationEnabledSetting", new NoOpForVirtualHook());

        // --- 只认 system / 只读操作：直接给安全默认值，别让异常冒到访客 ---
        addMethodHook("addPermission", new ConstantBinderHook(Boolean.TRUE));
        addMethodHook("addPermissionAsync", new ConstantBinderHook(Boolean.TRUE));
        addMethodHook("removePermission", new ConstantBinderHook(null, true));
        addMethodHook("performDexOpt", new ConstantBinderHook(Boolean.TRUE));
        addMethodHook("performDexOptIfNeeded", new ConstantBinderHook(Boolean.FALSE));
        addMethodHook("performDexOptSecondary", new ConstantBinderHook(Boolean.TRUE));
        addMethodHook("performDexOptMode", new ConstantBinderHook(Boolean.TRUE));
        addMethodHook("addOnPermissionsChangeListener", new ConstantBinderHook(null, true));
        addMethodHook("removeOnPermissionsChangeListener", new ConstantBinderHook(null, true));
        addMethodHook("notifyDexLoad", new ConstantBinderHook(null, true));
        addMethodHook("notifyPackageUse", new ConstantBinderHook(null, true));
        addMethodHook("setInstantAppCookie", new ConstantBinderHook(Boolean.FALSE));
        addMethodHook("isInstantApp", new ConstantBinderHook(Boolean.FALSE));
        addMethodHook("setApplicationCategoryHint", new ConstantBinderHook(null, true));
        addMethodHook("setComponentEnabledSetting", new ConstantBinderHook(null, true));
        addMethodHook("setComponentEnabledSettings", new ConstantBinderHook(null, true));

        // 老 ROM 上「所有文件访问」的权限判定走 IPackageManager，
        // R+ 才挪到 IPermissionManager（那里另有 hook）。
        addMethodHook("checkPermission", new AllFilesAccessPermissionHook());
        addMethodHook("checkUidPermission", new AllFilesAccessPermissionHook());
    }

    /** 「包名 / uid / 组件名 → 宿主」这一族。 */
    private void bindRewriteHooks() {
        // uid → 包名反查：QQ/MSF 收到 binder 调用后会用 Binder.getCallingUid() 反查包名判断
        // 「是不是本应用发的」，查到宿主包名就丢弃请求
        // （MSF_Alive_Log found invalid uid call 10205），SSO 全链路超时。
        addMethodHook("getPackagesForUid", new PackagesForUidHook());
        addMethodHook("getNameForUid", new NameForUidHook());
        addMethodHook("getNamesForUids", new NamesForUidsHook());
        addMethodHook("getUidForSharedUser", new VirtualOnlyHook(-1));
        // getFlagsForUid / getPrivateFlagsForUid / isUidPrivileged 刻意<b>不</b> hook：
        // 它们的入参是 uid 而不是包名，而访客与宿主同 uid，一律回答 0/false 会把宿主
        // 自己的标志位一起改错（例如 isUidPrivileged(1000) 本应为 true）。
        // 这类查询对虚拟包的「存在性」没有影响，交给真实 PMS 即可。

        // 组件 / 应用启用状态：虚拟包在真实 PMS 里不存在，查到的是 DEFAULT(0)。
        // 不少启动器 / 组件管理器把 DEFAULT 当作「未明确启用」，直接把虚拟应用标成已停用。
        addMethodHook("getComponentEnabledSetting", new ComponentEnabledHook());
        addMethodHook("getApplicationEnabledSetting", new ApplicationEnabledHook());

        addMethodHook("getInstallerPackageName", new InstallerPackageHook());
        addMethodHook("getInstallSourceInfo", new InstallSourceInfoHook());
    }

    /** 「装着的应用列表 / 能匹配 Intent 的组件」这一族：虚拟 + 真实合并。 */
    private void bindEnumerationHooks() {
        addMethodHook("getInstalledPackages", new InstalledListHook(true));
        addMethodHook("getInstalledApplications", new InstalledListHook(false));
        addMethodHook("getAllPackages", new AllPackagesHook());
        addMethodHook("queryIntentActivities", new QueryIntentHook(QueryKind.ACTIVITIES));
        addMethodHook("queryIntentReceivers", new QueryIntentHook(QueryKind.RECEIVERS));
        addMethodHook("queryIntentServices", new QueryIntentHook(QueryKind.SERVICES));
        addMethodHook("queryIntentContentProviders", new QueryIntentHook(QueryKind.PROVIDERS));
    }

    private void bindSignatureHooks() {
        // 签名校验：访客与宿主签名不同，checkSignatures(guest, guest) 在真实 PMS 上返回
        // SIGNATURE_NO_MATCH，常见的「是否被重新打包」自检会因此误判。
        addMethodHook("checkSignatures", new CheckSignaturesHook());
        addMethodHook("checkUidSignatures", new CheckUidSignaturesHook());
    }

    // ---------------------------------------------------------------- 通用 hook 基类

    /** 固定返回值；{@code interceptNull} 用于「正确答案就是 null」的接口。 */
    static class ConstantBinderHook extends BinderMethodHook {
        private final Object mResult;
        private final boolean mInterceptNull;

        ConstantBinderHook(Object result) {
            this(result, false);
        }

        ConstantBinderHook(Object result, boolean interceptNull) {
            this.mResult = result;
            this.mInterceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            return mResult;
        }

        @Override
        protected boolean returnsNullResult() {
            return mInterceptNull;
        }
    }

    /**
     * 「只对虚拟包生效」的固定返回值 hook。
     *
     * <p>比 {@link ConstantBinderHook} 安全：宿主 / 系统应用的查询仍然交给真实 PMS，
     * 只有虚拟包（真实 PMS 必然不认识）才被拦下。参数里没有任何包名 / 组件名时不动。</p>
     */
    static class VirtualOnlyHook extends BinderMethodHook {

        private final Object mValue;
        private final boolean mInterceptNull;
        private final ThreadLocal<Boolean> mIntercepted = new ThreadLocal<>();

        VirtualOnlyHook(Object result) {
            this(result, false);
        }

        VirtualOnlyHook(Object result, boolean interceptNull) {
            this.mValue = result;
            this.mInterceptNull = interceptNull;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            boolean hit = mentionsVirtualPackage(args);
            if (mValue != null) {
                // 有实际返回值时基类不会去问 returnsNullResult()，别把标记留在
                // ThreadLocal 里（binder 线程池是复用的，残留会跨请求存活）。
                mIntercepted.remove();
                return hit ? mValue : null;
            }
            mIntercepted.set(hit);
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            Boolean hit = mIntercepted.get();
            mIntercepted.remove();
            // 只有「真的命中虚拟包」并且这个 hook 声明了允许 null 结果时才生效。
            // 不能直接返回 mInterceptNull：那会让「非虚拟包」的查询也被本地吞成 null，
            // 宿主 / 系统应用的 getSuspendedPackageAppExtras 之类会被一并抹掉。
            return Boolean.TRUE.equals(hit) && mInterceptNull;
        }
    }

    /**
     * 对虚拟包「假装成功、什么都不做」；其余包原样转发。
     *
     * <p>专供<b>会改状态</b>的接口：把访客包名改写成宿主包名会作用到宿主自己身上
     * （停用宿主 / 吊销宿主权限），而虚拟包在真实 PMS 里又根本不存在，所以正确语义就是
     * 本地吞掉。返回 null 且 {@link #returnsNullResult()} 为 true，表示「这个事务已经处理完」。</p>
     */
    static class NoOpForVirtualHook extends BinderMethodHook {

        /**
         * 本次调用是否「已经本地吞掉」。
         *
         * <p>{@link #returnsNullResult()} 是<b>方法级</b>的常量开关，而本 hook 需要按参数
         * 决定拦不拦。所以在 {@link #beforeHook} 里记录判定结果，{@link #returnsNullResult()}
         * 再读它。用 {@link ThreadLocal} 是因为 binder 事务在调用线程里同步完成，
         * {@code beforeHook} 与 {@code returnsNullResult()} 一定同线程。</p>
         */
        private final ThreadLocal<Boolean> mIntercepted = new ThreadLocal<>();

        @Override
        protected Object beforeHook(Object[] args) {
            boolean intercept = mentionsVirtualPackage(args);
            mIntercepted.set(intercept);
            // 命中虚拟包 → 返回 null（配合下面的 returnsNullResult()==true 即「本地成功」）；
            // 否则也返回 null，但那时会真的转发给真实服务。
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            Boolean intercepted = mIntercepted.get();
            mIntercepted.remove();
            return Boolean.TRUE.equals(intercepted);
        }
    }

    /** 参数里是否出现了「装着」的虚拟包名 / 组件。 */
    private static boolean mentionsVirtualPackage(Object[] args) {
        if (args == null) {
            return false;
        }
        for (Object arg : args) {
            if (arg instanceof String) {
                if (isVirtualPackage((String) arg)) {
                    return true;
                }
            } else if (arg instanceof ComponentName) {
                if (isVirtualPackage(((ComponentName) arg).getPackageName())) {
                    return true;
                }
            }
        }
        return false;
    }

    /** 「所有文件访问」在旧版 {@code IPackageManager} 上的放行。 */
    static class AllFilesAccessPermissionHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (AllFilesAccess.isSupported()
                    && AllFilesAccess.hasManageExternalStoragePermission(args)) {
                return PackageManager.PERMISSION_GRANTED;
            }
            return null;
        }
    }

    /** 虚拟包里装着 → 恒可用；否则交给真实 PMS。 */
    static class VirtualAppAvailableHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String pkg = firstString(args);
            if (pkg != null && isVirtualPackage(pkg)) {
                return Boolean.TRUE;
            }
            return null;
        }
    }

    /** {@code canForwardTo(intent, resolvedType, sourceUserId, targetUserId)}：只允许同用户。 */
    static class CanForwardToHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args != null && args.length > 3
                    && args[2] instanceof Integer && args[3] instanceof Integer) {
                return (int) args[2] == (int) args[3];
            }
            return null;
        }
    }

    // ---------------------------------------------------------------- 查询 hook

    static class PackageInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().getPackageInfo(packageName, flags, BClient.getUserId());
        }
    }

    /**
     * {@code getPackageInfoVersioned(VersionedPackage, long, int)}。
     *
     * <p>Android 14+ 的 {@code ApplicationPackageManager#getPackageInfo} 走的就是这个入口
     * （{@code VersionedPackage} 带版本号，版本不匹配返回 null）。旧实现完全没 hook，
     * 于是访客的版本号查询全部落到真实 PMS → {@code NameNotFoundException}。</p>
     */
    static class VersionedPackageInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || args[0] == null) {
                return null;
            }
            String packageName = versionedPackageName(args[0]);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            PackageInfo info = BPackageManager.get().getPackageInfo(packageName, flags,
                    BClient.getUserId());
            if (info == null) {
                return null;
            }
            // VersionedPackage 带版本号：版本不一致时真实 PMS 会回答 null，
            // 这里保持同样语义，否则调用方会误判「已安装但版本不同」为「已安装同版本」。
            long requested = versionedPackageVersionCode(args[0]);
            if (requested >= 0 && info.getLongVersionCode() != requested) {
                return null;
            }
            return info;
        }
    }

    static class ApplicationInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().getApplicationInfo(packageName, flags,
                    BClient.getUserId());
        }
    }

    /** 四种组件级查询（{@code ComponentName} + flags + userId）。 */
    static class ComponentInfoHook extends BinderMethodHook {
        private final ComponentKind mKind;

        ComponentInfoHook(ComponentKind kind) {
            this.mKind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            ComponentName component = firstComponent(args);
            if (component == null || !isVirtualPackage(component.getPackageName())) {
                // 宿主 / 系统组件交给真实 PMS。
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return query(component, flags);
        }

        private Object query(ComponentName component, long flags) {
            BPackageManager pm = BPackageManager.get();
            int userId = BClient.getUserId();
            switch (mKind) {
                case ACTIVITY:
                    return pm.getActivityInfo(component, flags, userId);
                case SERVICE:
                    return pm.getServiceInfo(component, flags, userId);
                case RECEIVER:
                    return pm.getReceiverInfo(component, flags, userId);
                case PROVIDER:
                    return pm.getProviderInfo(component, flags, userId);
                default:
                    return null;
            }
        }
    }

    enum ComponentKind {
        ACTIVITY, SERVICE, RECEIVER, PROVIDER
    }

    static class ResolveIntentHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            // 签名是 resolveIntent(Intent, String resolvedType, long flags, int userId)；
            // flags 在部分版本上是 int，用 flagsOf 统一。
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            // 虚拟包里没有就返回 null 交给真实 PMS：宿主与系统应用仍然要能被解析。
            return BPackageManager.get().resolveIntent(intent, resolvedType, flags,
                    BClient.getUserId());
        }
    }

    static class ResolveServiceHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            Intent intent = firstIntent(args);
            if (intent == null) {
                return null;
            }
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            return BPackageManager.get().resolveService(intent, flags, resolvedType,
                    BClient.getUserId());
        }
    }

    static class ResolveContentProviderHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String authority = firstString(args);
            if (authority == null) {
                return null;
            }
            long flags = flagsOf(argAt(args, 1));
            return BPackageManager.get().resolveContentProvider(authority, flags,
                    BClient.getUserId());
        }
    }

    /**
     * {@code queryContentProviders(processName, uid, flags, metadataKey)}。
     *
     * <p>服务端本来就要按 (processName, uid) 过滤，但真实 PMS 对虚拟包名一无所知，
     * 所以这里必须整体接管而不是「有结果才拦」。</p>
     */
    static class QueryContentProvidersHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            long flags = flagsOf(argAt(args, 2));
            List<ProviderInfo> providers = BPackageManager.get().queryContentProviders(
                    BClient.getVProcessName(), Process.myUid(), flags, BClient.getUserId());
            if (providers == null) {
                return null;
            }
            return ParceledListSliceCompat.create(providers);
        }
    }

    static class TargetSdkVersionHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            ApplicationInfo info = BPackageManager.get().getApplicationInfo(packageName, 0,
                    BClient.getUserId());
            return info != null ? info.targetSdkVersion : 0;
        }
    }

    static class PackagesHoldingPermissionsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof String[])) {
                return null;
            }
            String[] permissions = (String[]) args[0];
            long flags = flagsOf(argAt(args, 1));
            List<PackageInfo> holding = new ArrayList<>();
            for (PackageInfo info : virtualPackages(flags)) {
                if (info != null && holdsAll(info, permissions)) {
                    holding.add(info);
                }
            }
            if (holding.isEmpty()) {
                return null;
            }
            return ParceledListSliceCompat.create(holding);
        }
    }

    // ---------------------------------------------------------------- uid / 组件状态

    /**
     * {@code getPackagesForUid(uid)}：本进程 uid 与访客虚拟 uid 都回答
     * 「访客包名 + 宿主包名」。
     *
     * <p>把宿主包名一起返回很重要：{@code getPackageInfo(getPackagesForUid(uid)[0])} 这类
     * 代码路径依赖它指向一个真实存在的包；只给访客包名时，任何「顺手校验一下包名」的框架代码
     * 都会抛 {@code NameNotFoundException}。</p>
     */
    static class PackagesForUidHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!isOwnUid(args)) {
                return null;
            }
            String guest = BClient.getVPackageName();
            if (guest == null) {
                return null;
            }
            String host = ProcessCore.getInstance().getHostPackageName();
            if (host == null || host.equals(guest)) {
                return new String[]{guest};
            }
            return new String[]{guest, host};
        }
    }

    /** {@code getNameForUid(uid)}：声明返回 {@code String}，只能给单个包名。 */
    static class NameForUidHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (!isOwnUid(args)) {
                return null;
            }
            return BClient.getVPackageName();
        }
    }

    /** {@code getNamesForUids(int[] uids)}：逐项映射，其它 uid 原样保留。 */
    static class NamesForUidsHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length == 0 || !(args[0] instanceof int[])) {
                return null;
            }
            int[] uids = (int[]) args[0];
            String guest = BClient.getVPackageName();
            if (guest == null || uids.length == 0) {
                return null;
            }
            int ownUid = Process.myUid();
            int vuid = BClient.getVUid();
            int clientUid = BClient.getUid();
            boolean touched = false;
            String[] names = new String[uids.length];
            for (int i = 0; i < uids.length; i++) {
                if (uids[i] == ownUid || uids[i] == vuid || uids[i] == clientUid) {
                    names[i] = guest;
                    touched = true;
                }
            }
            return touched ? names : null;
        }
    }

    /** {@code getComponentEnabledSetting}：虚拟包恒 ENABLED。 */
    static class ComponentEnabledHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            ComponentName component = firstComponent(args);
            if (component == null || !isVirtualPackage(component.getPackageName())) {
                return null;
            }
            return PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
        }
    }

    /** {@code getApplicationEnabledSetting(packageName, userId)}：虚拟包恒 ENABLED。 */
    static class ApplicationEnabledHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            return PackageManager.COMPONENT_ENABLED_STATE_ENABLED;
        }
    }

    /**
     * {@code getInstallerPackageName(packageName)}。
     *
     * <p>旧实现恒返回 {@code "com.android.vending"}，连宿主自己的包也返回它 ——
     * Google Play 自身与各种「是否来自官方商店」的检测都会因此走错分支。现在只对虚拟包回答。</p>
     */
    static class InstallerPackageHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            return "com.android.vending";
        }
    }

    /** {@code getInstallSourceInfo(packageName, userId)}：虚拟包没有安装来源，给 null。 */
    static class InstallSourceInfoHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String packageName = firstString(args);
            if (packageName == null || !isVirtualPackage(packageName)) {
                return null;
            }
            return null;
        }

        @Override
        protected boolean returnsNullResult() {
            // 必须显式声明「我就是返回 null」：否则会被当成「不拦截」而转发给真实 PMS，
            // 那里对虚拟包名会抛 NameNotFoundException。
            return true;
        }
    }

    // ---------------------------------------------------------------- 列表 / 枚举

    /**
     * {@code getInstalledPackages} / {@code getInstalledApplications}：虚拟 + 真实合并去重。
     *
     * <p>旧实现只返回虚拟包列表，宿主与系统应用被整体抹掉：访客里的
     * {@code getInstalledApplications()} 只能看到自己，任何「列出设备上所有应用」的界面
     * （分享面板、应用锁、文件管理器）都会残缺；而 {@code queryIntentActivities} 又走合并，
     * 两者数量对不上会让排序 / 分页逻辑直接错乱。</p>
     */
    static class InstalledListHook extends BinderMethodHook {
        private final boolean mPackages;
        private final ThreadLocal<Long> mFlags = new ThreadLocal<>();

        InstalledListHook(boolean packages) {
            this.mPackages = packages;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            mFlags.set(flagsOf(argAt(args, 0)));
            // 必须先拿到真实结果才能合并，这里不截断。
            return null;
        }

        @Override
        protected Object afterHook(Object result, Method method) {
            Long flags = mFlags.get();
            mFlags.remove();
            List<?> virtual = mPackages
                    ? virtualPackages(flags != null ? flags : 0L)
                    : virtualApplications(flags != null ? flags : 0L);
            if (virtual.isEmpty()) {
                return result;
            }
            List<Object> merged = new ArrayList<>(virtual.size() + 8);
            Set<String> seen = new LinkedHashSet<>();
            for (Object item : virtual) {
                String name = packageNameOf(item);
                if (name != null && seen.add(name)) {
                    merged.add(item);
                }
            }
            for (Object item : asList(result)) {
                String name = packageNameOf(item);
                if (name != null && seen.add(name)) {
                    merged.add(item);
                }
            }
            return ParceledListSliceCompat.create(merged);
        }
    }

    /**
     * {@code getAllPackages()}：虚拟包名 + 真实包名合并。
     *
     * <p>只返回虚拟包名会让「枚举设备上所有包」的代码看不到宿主与系统应用；反过来
     * 只返回真实包名则连自己都看不见。合并去重才是与 {@code getInstalledPackages}
     * 一致的语义。</p>
     */
    static class AllPackagesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            // 需要真实结果才能合并，不截断。
            return null;
        }

        @Override
        @SuppressWarnings("unchecked")
        protected Object afterHook(Object result, Method method) {
            List<String> virtual = new ArrayList<>();
            for (PackageInfo info : virtualPackages(0)) {
                if (info != null && info.packageName != null) {
                    virtual.add(info.packageName);
                }
            }
            if (virtual.isEmpty()) {
                return result;
            }
            Set<String> merged = new LinkedHashSet<>(virtual);
            if (result instanceof List) {
                for (Object item : (List<Object>) result) {
                    if (item instanceof String) {
                        merged.add((String) item);
                    }
                }
            }
            return new ArrayList<>(merged);
        }
    }

    /** {@code queryIntent*}：虚拟包结果 + 真实结果合并。 */
    static class QueryIntentHook extends BinderMethodHook {
        private final QueryKind mKind;
        private final ThreadLocal<Object[]> mArgs = new ThreadLocal<>();

        QueryIntentHook(QueryKind kind) {
            this.mKind = kind;
        }

        @Override
        protected Object beforeHook(Object[] args) {
            mArgs.set(args);
            // 需要真实结果才能合并，不截断。
            return null;
        }

        @Override
        protected Object afterHook(Object result, Method method) {
            Object[] args = mArgs.get();
            mArgs.remove();
            if (args == null) {
                return result;
            }
            Intent intent = firstIntent(args);
            if (intent == null) {
                return result;
            }
            String resolvedType = argAt(args, 1) instanceof String ? (String) args[1] : null;
            long flags = flagsOf(argAt(args, 2));
            List<ResolveInfo> virtual = queryVirtual(intent, resolvedType, flags);
            if (virtual == null || virtual.isEmpty()) {
                return result;
            }
            List<ResolveInfo> merged = new ArrayList<>(virtual);
            Set<String> seen = new LinkedHashSet<>();
            for (ResolveInfo info : virtual) {
                String key = componentKey(info);
                if (key != null) {
                    seen.add(key);
                }
            }
            List<ResolveInfo> real = toResolveInfoList(result);
            if (real != null) {
                for (ResolveInfo info : real) {
                    String key = componentKey(info);
                    if (key != null && !seen.add(key)) {
                        continue;
                    }
                    merged.add(info);
                }
            }
            return ParceledListSliceCompat.create(merged);
        }

        private List<ResolveInfo> queryVirtual(Intent intent, String resolvedType, long flags) {
            BPackageManager pm = BPackageManager.get();
            int userId = BClient.getUserId();
            switch (mKind) {
                case ACTIVITIES:
                    return pm.queryIntentActivities(intent, flags, resolvedType, userId);
                case RECEIVERS:
                    return pm.queryBroadcastReceivers(intent, flags, resolvedType, userId);
                case SERVICES:
                    return pm.queryIntentServices(intent, flags, resolvedType, userId);
                case PROVIDERS:
                    List<ProviderInfo> providers = pm.queryContentProviders(
                            BClient.getVProcessName(), Process.myUid(), flags, userId);
                    if (providers == null) {
                        return null;
                    }
                    List<ResolveInfo> resolved = new ArrayList<>(providers.size());
                    for (ProviderInfo info : providers) {
                        ResolveInfo ri = new ResolveInfo();
                        ri.providerInfo = info;
                        resolved.add(ri);
                    }
                    return resolved;
                default:
                    return null;
            }
        }
    }

    enum QueryKind {
        ACTIVITIES, RECEIVERS, SERVICES, PROVIDERS
    }

    static class CheckSignaturesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            String pkg1 = argAt(args, 0) instanceof String ? (String) args[0] : null;
            String pkg2 = argAt(args, 1) instanceof String ? (String) args[1] : null;
            if (pkg1 == null || pkg2 == null) {
                return null;
            }
            if (pkg1.equals(pkg2) && isVirtualPackage(pkg1)) {
                return PackageManager.SIGNATURE_MATCH;
            }
            return null;
        }
    }

    /**
     * {@code checkUidSignatures(uid1, uid2)}：访客与宿主同 uid，同 uid 恒等。
     *
     * <p>真实 PMS 对 {@code checkUidSignatures(hostUid, hostUid)} 本来就返回 MATCH，
     * 所以只有「虚拟 uid」参与时才需要接管。</p>
     */
    static class CheckUidSignaturesHook extends BinderMethodHook {
        @Override
        protected Object beforeHook(Object[] args) {
            if (args == null || args.length < 2
                    || !(args[0] instanceof Integer) || !(args[1] instanceof Integer)) {
                return null;
            }
            int uid1 = (Integer) args[0];
            int uid2 = (Integer) args[1];
            if (uid1 == uid2 && (uid1 == BClient.getVUid() || uid1 == BClient.getUid())) {
                return PackageManager.SIGNATURE_MATCH;
            }
            return null;
        }
    }

    // ---------------------------------------------------------------- 静态辅助

    private static boolean isVirtualPackage(String packageName) {
        return packageName != null
                && BPackageManager.get().isInstalled(packageName, BClient.getUserId());
    }

    private static boolean isOwnUid(Object[] args) {
        if (args == null || args.length == 0 || !(args[0] instanceof Integer)) {
            return false;
        }
        int uid = (Integer) args[0];
        return uid == Process.myUid() || uid == BClient.getVUid() || uid == BClient.getUid();
    }

    private static Object argAt(Object[] args, int index) {
        return args != null && index >= 0 && index < args.length ? args[index] : null;
    }

    /** {@code VersionedPackage.getPackageName()}（API 26+ 的公开方法）。 */
    private static String versionedPackageName(Object versioned) {
        try {
            Object name = versioned.getClass().getMethod("getPackageName").invoke(versioned);
            return name instanceof String ? (String) name : null;
        } catch (Throwable ignored) {
            return null;
        }
    }

    /** {@code VersionedPackage.getLongVersionCode()}；取不到返回 -1（表示「不校验版本」）。 */
    private static long versionedPackageVersionCode(Object versioned) {
        try {
            Object code = versioned.getClass().getMethod("getLongVersionCode").invoke(versioned);
            if (code instanceof Long) {
                return (Long) code;
            }
            return -1L;
        } catch (Throwable ignored) {
            return -1L;
        }
    }

    private static List<PackageInfo> virtualPackages(long flags) {
        List<PackageInfo> list = BPackageManager.get().getInstalledPackages(flags,
                BClient.getUserId());
        return list != null ? list : Collections.<PackageInfo>emptyList();
    }

    private static List<ApplicationInfo> virtualApplications(long flags) {
        List<ApplicationInfo> list = BPackageManager.get().getInstalledApplications(flags,
                BClient.getUserId());
        return list != null ? list : Collections.<ApplicationInfo>emptyList();
    }

    @SuppressWarnings("unchecked")
    private static List<Object> asList(Object result) {
        if (result instanceof List) {
            return (List<Object>) result;
        }
        List<?> unwrapped = ParceledListSliceCompat.getList(result);
        if (unwrapped != null) {
            return (List<Object>) unwrapped;
        }
        return Collections.emptyList();
    }

    @SuppressWarnings("unchecked")
    private static List<ResolveInfo> toResolveInfoList(Object result) {
        if (result instanceof List) {
            return (List<ResolveInfo>) result;
        }
        List<?> unwrapped = ParceledListSliceCompat.getList(result);
        if (unwrapped != null) {
            return (List<ResolveInfo>) unwrapped;
        }
        return null;
    }

    /** 列表项（{@code PackageInfo} / {@code ApplicationInfo}）的包名。 */
    private static String packageNameOf(Object item) {
        if (item instanceof PackageInfo) {
            return ((PackageInfo) item).packageName;
        }
        if (item instanceof ApplicationInfo) {
            return ((ApplicationInfo) item).packageName;
        }
        return null;
    }

    private static String componentKey(ResolveInfo info) {
        if (info == null) {
            return null;
        }
        if (info.activityInfo != null) {
            return info.activityInfo.packageName + '/' + info.activityInfo.name;
        }
        if (info.serviceInfo != null) {
            return info.serviceInfo.packageName + '/' + info.serviceInfo.name;
        }
        if (info.providerInfo != null) {
            return info.providerInfo.packageName + '/' + info.providerInfo.name;
        }
        return null;
    }

    /** 虚拟包是否声明了全部给定权限。 */
    private static boolean holdsAll(PackageInfo info, String[] permissions) {
        if (permissions == null || permissions.length == 0) {
            return true;
        }
        if (info.requestedPermissions == null) {
            return false;
        }
        Set<String> requested = new LinkedHashSet<>();
        Collections.addAll(requested, info.requestedPermissions);
        for (String permission : permissions) {
            if (permission != null && !requested.contains(permission)) {
                return false;
            }
        }
        return true;
    }
}
